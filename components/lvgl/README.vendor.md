# LVGL source provenance

LVGL 9.6.0 from https://github.com/lvgl/lvgl, tag `v9.6.0`, commit
`80ca777e37a2b176770726a02e07a6fb79ef0b39`.

This project vendors upstream `src/`, `include/`, `lvgl.h`, `lv_version.h`,
and `LICENCE.txt`. The local `lv_conf.h` and `CMakeLists.txt` configure the
ESP-IDF build. No upstream source file is modified. The project dependency
lock records the exact resulting tree hash.

The renderer uses RGB565 software drawing. A full logical canvas and native
rotated frame are allocated in Octal PSRAM; SPI2 transfers through a 3840-byte
internal DMA buffer. All LVGL calls run on the dedicated core-1 display task.
