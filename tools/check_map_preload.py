"""Test resident and fallback map atlas reads in the linked MIPS game."""
import struct

from unicorn import UC_HOOK_CODE
from unicorn.mips_const import UC_MIPS_REG_A0, UC_MIPS_REG_PC, UC_MIPS_REG_RA, UC_MIPS_REG_V0

from check_weather import MASK, PAK, Renderer

ARENA = 0x80800000


class PreloadRenderer(Renderer):
    def __init__(self, pack):
        super().__init__(pack)
        self.reads = []
        self.limit = 3 * 1024 * 1024
        self.allocated = False
        self.requests = []
        self.cpu.mem_map(ARENA & MASK, self.limit)
        for name, hook in (("game_alloc", self.allocate), ("game_free", self.free)):
            addr = self.sym[name]
            self.cpu.hook_add(UC_HOOK_CODE, hook, begin=addr, end=addr)

    def read_at(self, cpu, *_):
        self.reads.append(cpu.reg_read(UC_MIPS_REG_A0))
        super().read_at(cpu)

    def allocate(self, cpu, *_):
        needed = cpu.reg_read(UC_MIPS_REG_A0)
        self.requests.append(needed)
        assert not self.allocated
        self.allocated = needed <= self.limit
        cpu.reg_write(UC_MIPS_REG_V0, ARENA if self.allocated else 0)
        cpu.reg_write(UC_MIPS_REG_PC, cpu.reg_read(UC_MIPS_REG_RA))

    def free(self, cpu, *_):
        assert self.allocated and cpu.reg_read(UC_MIPS_REG_A0) == ARENA
        self.allocated = False
        cpu.reg_write(UC_MIPS_REG_PC, cpu.reg_read(UC_MIPS_REG_RA))

    def offsets(self, ident):
        atlas = self.call("atlas", ident)
        assert atlas
        count = struct.unpack("<H", self.cpu.mem_read((atlas & MASK) + 6, 2))[0]
        offsets = struct.unpack(f"<{count+1}I", self.cpu.mem_read((atlas & MASK) + 12, 4*(count+1)))
        return atlas, offsets


def main():
    with PAK.open("rb") as pack:
        cpu = PreloadRenderer(pack)
        original, _, _ = cpu.terrain(742)
        _, offsets = cpu.offsets(741)
        atlas, portal = cpu.offsets(8345)
        first = next(i for i, offset in enumerate(portal[:-1]) if (offset - portal[0]) % 4 == 2)
        ids = ARENA + 3*1024*1024 - 16
        cpu.put(ids, struct.pack("<2H", 741, 8345))
        cpu.reads.clear()
        cpu.call("map_images_preload", ids, 2)
        assert cpu.allocated and cpu.reads[0] == offsets[0]
        assert cpu.reads == list(range(offsets[0], offsets[-1], 64*1024)) + [portal[0]]
        cpu.reads.clear()
        pinned, _, _ = cpu.terrain(742)
        assert pinned == original and cpu.reads == []
        data = cpu.call("frame_data", 8345, atlas, first)
        start, end = portal[first:first+2]
        terrain_size = (offsets[-1] - offsets[0] + 3) & ~3
        assert data == ARENA + terrain_size + start - portal[0]
        pack.seek(start)
        assert bytes(cpu.cpu.mem_read(data & MASK, end-start)) == pack.read(end-start)
        cpu.call("map_images_release")
        assert not cpu.allocated

        # Map entry can proceed when RAM will fit only a smaller atlas.
        cpu.limit = 768*1024
        cpu.requests.clear()
        cpu.reads.clear()
        small, small_offsets = cpu.offsets(737)
        cpu.put(ids, struct.pack("<2H", 741, 737))
        cpu.call("map_images_preload", ids, 2)
        assert len(cpu.requests) > 1 and cpu.allocated
        assert cpu.reads and cpu.reads[0] == small_offsets[0]
        assert cpu.call("frame_data", 737, small, 0) == ARENA
        expected, _, _ = cpu.terrain(742)
        assert expected == original

        # A completely exhausted heap returns to the original streaming path.
        cpu.limit = 0
        cpu.call("map_images_preload", ids, 2)
        assert not cpu.allocated
        fallback, _, _ = cpu.terrain(742)
        assert fallback == original
        cpu.call("map_images_release")
    print("OK: contiguous reads, unaligned frame tables, unchanged RGB565, release and low-memory fallback")


if __name__ == "__main__":
    main()
