"""Test the linked H2 minimap, using temporary actor records in CPU memory only."""
import struct

from check_weather import Renderer, FRAME, PAK, PIXELS, ROOT


def main():
    raw = (ROOT / "data/minimap.bin").read_bytes()
    magic, count = struct.unpack_from("<4sI", raw)
    assert magic == b"H2MM" and count == 30
    maps = {mid: (ww, wh, w, h, offset) for mid, ww, wh, w, h, offset in
            struct.iter_unpack("<HHHBBI", raw[8:8 + 12 * count])}
    blank = bytes(PIXELS * 2)
    with PAK.open("rb") as pack:
        cpu = Renderer(pack)
        assert set(cpu.maps) == set(maps) and len(maps) == count

        def put(field, fmt, *values, offset=0):
            cpu.put(cpu.vars["g_" + field] + offset, struct.pack("<" + fmt, *values))

        def draw():
            return cpu.frame(blank, "minimap_draw", FRAME)

        def hit(x, y):
            return cpu.call("minimap_hit", x, y)

        def select(mid):
            cpu.call("minimap_select", mid)

        # Independent full-frame comparison. Only the viewport is drawn on
        # top of the static artwork when there is no active actor.
        put("active_actor_slot", "B", 5)
        for mid, (ww, wh, w, h, offset) in maps.items():
            select(mid)
            pack.seek(cpu.maps[mid][0] + 6)
            cols, rows = struct.unpack("<HH", pack.read(4))
            assert (ww, wh) == (32 * cols + 32, 8 * rows + 32), mid
            left, top = 476 - (w + 8), 4
            assert hit(left - 5, top) == 0 and hit(left - 4, top) == 1
            assert hit(455, 15) == 1 and hit(455, 16) == 1
            assert hit(455, h + 15) == 1 and hit(455, h + 16) == 0
            palette = struct.unpack_from("<256H", raw, offset)
            expected = bytearray(blank)
            view = memoryview(expected).cast("H")
            for i in range((w + 8) * (h + 8)):
                y, x = divmod(i, w + 8)
                view[(top + y) * 480 + left + x] = palette[raw[offset + 512 + i]]
            for x in range(479 * w // ww + 1):
                for y in range(271 * h // wh + 1):
                    if x in (0, 479 * w // ww) or y in (0, 271 * h // wh):
                        view[(8 + y) * 480 + left + 4 + x] = 0xf6af
            assert draw() == expected, ("panel", mid)

        for mid in (0, 65535):
            select(mid)
            assert draw() == blank and hit(455, 10) == 0

        select(742)
        expanded = draw()
        cpu.call("minimap_toggle")
        assert cpu.call("minimap_redraw_pending") == 1
        assert hit(455, 10) == 1 and hit(455, 45) == 0
        assert hit(432, 29) == 1 and hit(431, 29) == 0
        tab = draw()
        assert cpu.call("minimap_redraw_pending") == 0
        assert tab != blank and tab != expanded
        assert all(436 <= i % 480 < 476 and 4 <= i // 480 < 26
                   for i, color in enumerate(memoryview(tab).cast("H")) if color)
        select(408)
        assert hit(455, 45) == 0
        cpu.call("minimap_toggle")
        assert hit(455, 45) == 1
        select(742)
        assert draw() == expanded
        ww, wh, w, h, _ = maps[742]

        def pos(x, y):
            return (8 + min(wh - 1, max(0, y)) * h // wh) * 480 + 472 - w + min(ww - 1, max(0, x)) * w // ww

        def pixels():
            return memoryview(draw()).cast("H")

        # Use the final actor slot to exercise actor stride and edge clipping.
        put("active_actor_slot", "B", 4)
        for x, y in ((1984, 1192), (-1, -1), (ww, wh)):
            put("actors_world_x", "h", x, offset=4 * 0x7d8)
            put("actors_world_y", "h", y, offset=4 * 0x7d8)
            assert pixels()[pos(x, y)] == 0xfffb
        put("actors_world_x", "h", 1984, offset=4 * 0x7d8)
        put("actors_world_y", "h", 1192, offset=4 * 0x7d8)
        center = pos(1984, 1192)
        # Diagonals have the same 2:1 aspect as the isometric terrain.
        for direction, step in enumerate((960, 478, -2, -482, -960, -478, 2, 482)):
            put("actors_facing", "B", direction, offset=4 * 0x7d8)
            assert pixels()[center + step] == 0xfec4, direction
        put("active_actor_slot", "B", 5)

        # Markers come from live records. Cover the last NPC and enemy slots.
        npc = 19 * 0x5c
        enemy = 49 * 0x1a8
        for ident, descriptor in ((1126, 0), (1, 8343)):
            put("npcs_id", "H", ident, offset=npc)
            put("npcs_id", "hhH", 1024, 800, descriptor, offset=npc + 0x1a)
            assert pixels()[pos(1024, 800)] == 0x26ff
        put("npcs_id", "H", 0, offset=npc)
        put("enemies_id", "H", 42, offset=enemy)
        put("enemies_id", "H", 500, offset=enemy + 0x18)
        put("enemies_id", "hh", 2048, 1200, offset=enemy + 0x40)
        put("enemies_id", "HHBB", 64, 150, 8, 24, offset=enemy + 0x46)
        put("enemies_id", "B", 2, offset=enemy + 8)
        assert draw() == expanded
        for kind in (1, 3):
            put("enemies_id", "B", kind, offset=enemy + 8)
            frame = pixels()
            assert frame[pos(2048, 1200)] == 0xf9e7
            assert frame[pos(56 * 32, 126 * 8)] == 0xf32a
        put("enemies_id", "H", 0, offset=enemy + 0x18)
        assert draw() == expanded
    print("OK", count, "maps, touch, folding, projection, 8 directions, portals and live bosses")


if __name__ == "__main__":
    main()
