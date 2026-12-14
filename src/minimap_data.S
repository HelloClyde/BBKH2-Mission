/* Little-endian indexed thumbnails. Keep them in the BDA so the original
   MISSION.PAK remains usable without a resource update. */
.section .rodata.minimap,"a",@progbits
.balign 4
.global mission_maps
.global mission_maps_end
mission_maps:
    .incbin "data/minimap.bin"
mission_maps_end:
.balign 4
