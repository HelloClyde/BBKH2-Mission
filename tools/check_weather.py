"""Run the linked H2 terrain and weather renderers on all maps in MISSION.PAK.

Only pack reads are supplied by the host. Previews show the actual terrain
layer, without actors, props or HUD. No device firmware or save is needed.
"""
from pathlib import Path
import hashlib
import re
import struct

from elftools.elf.elffile import ELFFile
from PIL import Image
from unicorn import Uc, UC_ARCH_MIPS, UC_MODE_MIPS32, UC_MODE_LITTLE_ENDIAN, UC_HOOK_CODE
from unicorn.mips_const import (UC_MIPS_REG_A0, UC_MIPS_REG_A1, UC_MIPS_REG_A2,
                                UC_MIPS_REG_A3, UC_MIPS_REG_PC, UC_MIPS_REG_RA,
                                UC_MIPS_REG_SP, UC_MIPS_REG_V0)

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
OUT = BUILD / "weather"
PAK = ROOT / "dist/应用/数据/使命/MISSION.PAK"
GROUPS = {
    "clear": (738,),
    "rain": (718, 723, 742),
    "mist": (408,),
    "leaves": (710, 714),
    "snow": (732, 746, 754, 758, 764, 768, 838),
    "sand": (774, 782, 788, 792, 796, 798, 800),
    "volcanic": (804, 808, 813, 817, 821, 825, 831, 833, 835),
}
ARGS = (UC_MIPS_REG_A0, UC_MIPS_REG_A1, UC_MIPS_REG_A2, UC_MIPS_REG_A3)
PIXELS = 480 * 272
MASK = 0x1fffffff
FRAME, MAP, END = 0x80200200, 0x80400000, 0x81c30000
GUARD = bytes(range(256)) * 2


class Renderer:
    def __init__(self, pack):
        self.pack = pack
        self.cpu = Uc(UC_ARCH_MIPS, UC_MODE_MIPS32 | UC_MODE_LITTLE_ENDIAN)
        self.cpu.mem_map(0x01c30000, 0x00350000)
        self.cpu.mem_map(MAP & MASK, 0x100000)
        # One isolated 256 KiB allocation, with 512 spare bytes on either side.
        self.cpu.mem_map((FRAME - len(GUARD)) & MASK, PIXELS * 2 + 2 * len(GUARD))
        with (BUILD / "mission.elf").open("rb") as stream:
            elf = ELFFile(stream)
            assert elf.little_endian and elf["e_machine"] == "EM_MIPS"
            for segment in elf.iter_segments():
                if segment["p_type"] == "PT_LOAD" and segment["p_filesz"]:
                    self.put(segment["p_vaddr"], segment.data())
            self.sym = {s.name: s["st_value"] for s in elf.get_section_by_name(".symtab").iter_symbols()}
        self.sp = self.sym["__stack_top"] - 64
        self.tiles = next(name for name in self.sym if name.startswith("map_draw_tile_region"))
        layout = (ROOT / "native/compat/data_layout.h").read_text("utf-8")
        self.vars = {key: int(addr, 16) for key, addr in
                     re.findall(r"#define (g_\w+) .*?(0x[0-9a-f]+)", layout)}
        magic, length, meta, size = struct.unpack_from("<8s3I", pack.read(32))
        assert magic == b"SMH2PAK1" and length == PAK.stat().st_size
        directory = pack.read(12*15001)
        self.maps = {i: (pos, n) for i, k, pos, n in struct.iter_unpack("<HHII", directory) if k == 3}
        self.put(self.sym["directory"], directory)
        self.put(self.sym["meta_size"], struct.pack("<I", size))
        self.put(self.sym["surfaces"], struct.pack("<I", FRAME))
        pack.seek(meta)
        self.put(self.sym["metadata"], pack.read(size))
        addr = self.sym["read_at"]
        self.cpu.hook_add(UC_HOOK_CODE, self.read_at, begin=addr, end=addr)

    def put(self, addr, data):
        self.cpu.mem_write(addr & MASK, data)

    def read_at(self, cpu, *_):
        offset, dest, size = (cpu.reg_read(r) for r in ARGS[:3])
        self.pack.seek(offset)
        data = self.pack.read(size)
        assert len(data) == size
        self.put(dest, data)
        cpu.reg_write(UC_MIPS_REG_V0, 1)
        cpu.reg_write(UC_MIPS_REG_PC, cpu.reg_read(UC_MIPS_REG_RA))

    def call(self, name, *args):
        self.cpu.reg_write(UC_MIPS_REG_SP, self.sp)
        self.cpu.reg_write(UC_MIPS_REG_RA, END)
        for reg, arg in zip(ARGS, args):
            self.cpu.reg_write(reg, arg & 0xffffffff)
        if len(args) == 5:  # MIPS o32 fifth argument.
            self.put(self.sp+16, struct.pack("<I", args[4] & 0xffffffff))
        self.cpu.emu_start(self.sym[name], END, timeout=5_000_000)
        assert self.cpu.reg_read(UC_MIPS_REG_PC) == END and self.cpu.reg_read(UC_MIPS_REG_SP) == self.sp, name
        return self.cpu.reg_read(UC_MIPS_REG_V0)

    def frame(self, base, name, *args):
        self.put(FRAME-len(GUARD), GUARD + base + GUARD)
        self.call(name, *args)
        data = self.cpu.mem_read((FRAME-len(GUARD)) & MASK, 2*(PIXELS+len(GUARD)))
        assert data[:len(GUARD)] == GUARD and data[-len(GUARD):] == GUARD, (name, args)
        return bytes(data[len(GUARD):-len(GUARD)])

    def terrain(self, ident):
        pos, size = self.maps[ident]
        self.pack.seek(pos)
        data = self.pack.read(size)
        cols, rows = struct.unpack_from("<HH", data, 6)
        assert 36 + cols*rows*4 <= size and cols*rows*4 <= 0x100000
        self.put(self.vars["g_core_lifecycle_state_part"], data[:36])
        self.put(self.vars["g_map_tiles"], struct.pack("<I", MAP))
        self.put(MAP, data[36:36+cols*rows*4])
        # Match the game's starting positions in the town and the riverside.
        x, y = {742: (1744, 1056), 408: (272, 208)}.get(ident, (cols*16 - 224, rows*4 - 120))
        self.put(self.vars["g_camera_x"], struct.pack("<h", x))
        self.put(self.vars["g_camera_y"], struct.pack("<h", y))
        base = self.frame(bytes(PIXELS*2), self.tiles, x//32-2, y//8-4, x//32+17, y//8+36)
        assert changed(base, bytes(PIXELS*2)) > PIXELS * 0.9, ("terrain", ident)
        return base, x, y


def changed(a, b):
    return sum(x != y for x, y in zip(memoryview(a).cast("H"), memoryview(b).cast("H")))


def main():
    OUT.mkdir(exist_ok=True)
    with PAK.open("rb") as pack:
        renderer = Renderer(pack)
        assert set(renderer.maps) == {i for ids in GROUPS.values() for i in ids}
        assert renderer.call("weather_for_map", 65535) == 0
        # Exercise elapsed-time rollover while the second scene is fading in.
        start = 0xffffdc00
        for kind, (name, ids) in enumerate(GROUPS.items()):
            for ident in ids:
                assert renderer.call("weather_for_map", ident) == kind, (name, ident)
                base, cx, cy = renderer.terrain(ident)
                def draw(delta, x=cx, y=cy):
                    return renderer.frame(base, "weather_draw", FRAME, ident, x, y, start+delta)
                assert draw(0) == base, ("fade", ident)
                first, second = draw(1800), draw(2320)
                visible, animated = changed(base, first), changed(first, second)
                if kind:
                    assert visible and animated, (ident, visible, animated)
                else:
                    assert not visible and not animated, ident
                draw(2870, -235, -137)
                draw(3570, 32767, 32767)
                print(ident, name, "changed", visible, "animated", animated)
                for suffix, raw in (("base", base), ("fx", first), ("later", second)):
                    image = Image.frombytes("RGB", (480, 272), raw, "raw", "BGR;16")
                    image.save(OUT / f"{ident}-{name}-{suffix}.png")
                start += 8192
    print("OK", len(renderer.maps), "maps, guarded RGB565, ELF SHA256",
          hashlib.sha256((BUILD/"mission.elf").read_bytes()).hexdigest())


if __name__ == "__main__":
    main()
