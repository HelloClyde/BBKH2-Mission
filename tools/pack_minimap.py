"""Pack the PC project's 30 existing overviews and HUD11 frame for H2.

The little-endian H2MM header is followed by sorted 12-byte directory entries.
Each entry points at a 256-color RGB565 palette and one byte per panel pixel.
Map dimensions exclude the 4-pixel frame. Coordinates use original world units.
"""
import argparse
import json
from pathlib import Path
import struct

from PIL import Image


OUTPUT = Path(__file__).resolve().parents[1] / "data" / "minimap.bin"
HEADER = struct.Struct("<4sI")
ENTRY = struct.Struct("<HHHBBI")
PADDING = 4
CORNER = 8
BOX = (90, 66)


def framed(overview, border):
    """Use the same logical 116x92 frame and unscaled corners as the PC HUD."""
    def rect(image, col, row):
        xs = (0, CORNER, image.width - CORNER, image.width)
        ys = (0, CORNER, image.height - CORNER, image.height)
        return xs[col], ys[row], xs[col + 1], ys[row + 1]

    w, h = overview.size
    panel = Image.new("RGB", (w + 2 * PADDING, h + 2 * PADDING), (32, 25, 15))
    panel.paste(overview, (PADDING, PADDING))
    for row in range(3):
        for col in range(3):
            if row == col == 1:
                continue
            left, top, right, bottom = rect(panel, col, row)
            piece = border.crop(rect(border, col, row)).resize(
                (right - left, bottom - top), Image.Resampling.LANCZOS
            )
            panel.paste(piece, (left, top), piece)
    return panel


def encode_panel(panel):
    indexed = panel.quantize(256, method=Image.Quantize.MEDIANCUT)
    palette = indexed.getpalette()
    colors = [((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
              for r, g, b in zip(palette[::3], palette[1::3], palette[2::3])]
    return struct.pack("<256H", *(colors + [0] * (256 - len(colors)))) + indexed.tobytes()


def pack(source, output=OUTPUT):
    manifest = json.loads((source / "manifest.json").read_text(encoding="utf-8"))
    maps = sorted(manifest["maps"], key=lambda item: item["map_id"])
    if len(maps) != 30 or len({entry["map_id"] for entry in maps}) != len(maps):
        raise ValueError("Expected 30 distinct game maps")

    with Image.open(source / manifest["frame"]["png"]) as image:
        border = image.convert("RGBA").resize((116, 92), Image.Resampling.LANCZOS)
    blob = bytearray(HEADER.size + ENTRY.size * len(maps))
    HEADER.pack_into(blob, 0, b"H2MM", len(maps))
    for i, entry in enumerate(maps):
        ww, wh = entry["world_width"], entry["world_height"]
        if ww != entry["columns"] * 32 + 32 or wh != entry["rows"] * 8 + 32:
            raise ValueError(f"Incorrect world dimensions for map {entry['map_id']}")
        # Scale the whole map without cropping or changing its orientation.
        scale = min(BOX[0] / ww, BOX[1] / wh)
        w, h = round(ww * scale), round(wh * scale)
        with Image.open(source / entry["png"]) as image:
            if image.size != (entry["width"], entry["height"]):
                raise ValueError(f"Incorrect overview dimensions for map {entry['map_id']}")
            overview = image.convert("RGB").resize((w, h), Image.Resampling.LANCZOS)
        ENTRY.pack_into(blob, HEADER.size + i * ENTRY.size,
                        entry["map_id"], ww, wh, w, h, len(blob))
        blob.extend(encode_panel(framed(overview, border)))
        blob.extend(bytes(-len(blob) % 4))

    output.parent.mkdir(exist_ok=True, parents=True)
    output.write_bytes(blob)
    print(f"{output}  {len(maps)} maps, {len(blob):,} bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True,
                        help="Path to BBKH1-Mission-PC/assets/mission-ui/minimap")
    parser.add_argument("--out", type=Path, default=OUTPUT)
    args = parser.parse_args()
    pack(args.source, args.out)
