"""Compare actual MIPS text output and cold font reads with and without preloading."""
import struct
from unicorn.mips_const import UC_MIPS_REG_A0, UC_MIPS_REG_PC, UC_MIPS_REG_RA, UC_MIPS_REG_V0
from check_map_preload import PreloadRenderer, ARENA
from check_weather import FRAME, MAP, PAK, PIXELS


class FontRenderer(PreloadRenderer):
    def allocate(self, cpu, *_):
        size = cpu.reg_read(UC_MIPS_REG_A0)
        offset = sum(self.requests)
        self.requests.append(size)
        assert offset + size <= self.limit
        cpu.reg_write(UC_MIPS_REG_V0, ARENA + offset)
        cpu.reg_write(UC_MIPS_REG_PC, cpu.reg_read(UC_MIPS_REG_RA))


def render(warm):
    with PAK.open("rb") as pack:
        cpu = FontRenderer(pack)
        pack.seek(20)
        cpu.put(cpu.sym["fonts"], pack.read(12))
        if warm:
            cpu.call("dialogue_fonts_load")
            assert len(cpu.reads) == 2
            cpu.reads.clear()
        cpu.put(MAP, "欢迎来到光明城，穿过城外草原就能找到村庄。".encode("gbk") + bytes(1))
        cpu.put(cpu.sp + 16, struct.pack("<3I", 65535, 0xffffffff, MAP))
        for h in (12, 16):
            cpu.call("text", FRAME, 10, h * 4, h)
        pixels = cpu.cpu.mem_read(FRAME & 0x1fffffff, PIXELS * 2)
        return pixels, len(cpu.reads)


if __name__ == "__main__":
    cold, before = render(False)
    warm, after = render(True)
    assert any(cold) and cold == warm and before > 0 and after == 0
    print("Identical text pixels, glyph reads", before, "->", after)
