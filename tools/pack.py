"""Pack the user's original 480x272 H1 assets for the H2 B drive."""
from pathlib import Path
import struct
import re

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "data"
PAK = ROOT / "dist" / "应用" / "数据" / "使命" / "MISSION.PAK"
INDEX = struct.Struct("<HHII")
IMAGE = struct.Struct("<HHBBHHH")
UINT = struct.Struct("<I")
RUN = struct.Struct("<H")
COUNT = 15001
VERSION = b"SMH2PAK1"
FONTS = ("ascii.bin", "HZK_LIB.BIN", "cjk16.bin")


def pack_is_current():
    """A directory change alone does not invalidate a compatible resource pack."""
    if not PAK.is_file():
        return False
    stat = PAK.stat()
    with PAK.open("rb") as src:
        if src.read(12) != struct.pack("<8sI", VERSION, stat.st_size):
            return False
    for name in ("DataLib.dat", "DataLibIndex.dat", *FONTS):
        path = DATA / name
        if path.is_file() and path.stat().st_mtime_ns > stat.st_mtime_ns:
            return False
    return True


def frame(blob, offset, width, height, step):
    """A table of scanline starts followed by transparent, solid and alpha spans.
    Pixels are aligned RGB565. A span never crosses a scanline.
    """
    channels = bytearray()
    total = width * height * step
    while len(channels) < total:
        run, = RUN.unpack_from(blob, offset)
        offset += 2
        n = run & 32767
        if not n:
            raise ValueError("empty RLE run")
        size = n * step if run & 32768 else step
        if offset + size > len(blob):
            raise ValueError("short RLE run")
        channels += blob[offset:offset+size] * (1 if run & 32768 else n)
        offset += size
    # A few H1 encoders leave a guard pixel after the last row.
    channels = channels[:total]
    table = bytearray((height+1)*4)
    body = bytearray()
    for y in range(height):
        UINT.pack_into(table, y*4, len(table)+len(body))
        line = channels[y*width*step:(y+1)*width*step]
        # The common transparent case is a full blank scanline.
        if line == b"\xff\0\xff"*width or (step == 4 and not any(line[3::4])):
            continue
        pos = 0
        for match in re.finditer(b"(?:\x01)+|(?:\x02)+", visibility(line, step)):
            start, end = match.span()
            alpha = match[0][0] == 2
            body += struct.pack("<HH", start, end-start | (0x8000 if alpha else 0))
            for p in range(start*step, end*step, step):
                b, g, r = line[p:p+3]
                body += RUN.pack((r >> 3) << 11 | (g >> 2) << 5 | b >> 3)
                if alpha:
                    body += RUN.pack(line[p+3])
            pos = end
    UINT.pack_into(table, height*4, len(table)+len(body))
    return table + body


def visibility(line, step):
    if step == 3:
        # H1 uses BGR magenta as a colour key.
        return bytes(0 if b == r == 255 and g == 0 else 1
                     for b, g, r in zip(line[::3], line[1::3], line[2::3]))
    return bytes(0 if not a or (b == r == 255 and not g) else 1 if a == 255 else 2
                 for b, g, r, a in zip(line[::4], line[1::4], line[2::4], line[3::4]))


def pack():
    PAK.parent.mkdir(parents=True, exist_ok=True)
    records = [r for r in INDEX.iter_unpack((DATA/"DataLibIndex.dat").read_bytes()) if r[3]]
    directory = bytearray(12*COUNT)
    metadata = bytearray()
    tmp = PAK.with_suffix(".part")
    largest = frames = 0
    with (DATA/"DataLib.dat").open("rb") as src, tmp.open("wb") as out:
        out.seek(32+len(directory))
        for ident, kind, offset, length in records:
            assert 0 < ident < COUNT
            src.seek(offset)
            raw = src.read(length)
            assert len(raw) == length
            if kind == 1:
                w,h,bits,flags,n,sw,sh = IMAGE.unpack_from(raw)
                assert bits in (24,32) and flags == 6 and w*h*n == sw*sh
                start = len(metadata)
                metadata.extend(raw[:12])
                for i in range(n):
                    origin, = UINT.unpack_from(raw, 12 + 4*i)
                    tile = frame(raw, origin, w,h,bits//8)
                    largest = max(largest,len(tile))
                    metadata.extend(UINT.pack(out.tell()))
                    out.write(tile)
                    frames += 1
                metadata.extend(UINT.pack(out.tell()))
                size = len(metadata)-start
            else:
                start = out.tell()
                out.write(raw)
                size = len(raw)
            INDEX.pack_into(directory, ident*12, ident, kind, start, size)
        locations = []
        for name in FONTS:
            locations.append(out.tell())
            out.write((DATA/name).read_bytes())
        meta = out.tell()
        out.write(metadata)
        size = out.tell()
        print(f"{len(records)} resources, {frames} frames, max {largest}, index {len(metadata)}, {size} bytes", flush=True)
        assert len(metadata) <= 112*1024 and largest <= 1100*1024
        out.seek(0)
        out.write(struct.pack("<8s6I",VERSION,size,meta,len(metadata),*locations))
        out.write(directory)
    tmp.replace(PAK)


if __name__ == "__main__":
    pack()
