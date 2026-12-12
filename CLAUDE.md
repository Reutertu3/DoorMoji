# CLAUDE.md — DoorMoji firmware

Instructions for AI coding agents that work on the DoorMoji firmware. The text follows ASD-STE100 (Simplified
Technical English).

## Before you change the code

1. Read [README.md](README.md) and [PROTOCOL.md](PROTOCOL.md).
2. The companion app is DoorMoji Studio (`/mnt/PM981/shared/Programming/2026/DoorMoji_Studio`). Its
   `src/proto.rs` is the other side of the protocol.

## Rules

- Write all documentation in ASD-STE100 style.
- Do not change the hardware values in `main/board.c` (pins, timings) without a reason from `Doc/` or a test on
  the board. The hardware does not change.
- Keep `main/proto.c`, `main/content.c` and `main/menu.c` free of ESP-IDF calls. The simulator (`sim/`) compiles
  them on the computer. The platform supplies `dm_inflate` and the `menu_platform` functions.
- A protocol change has four parts: `main/proto.c`, `src/proto.rs` of DoorMoji Studio, the tests of the two, and
  PROTOCOL.md. Do them in one change.
- Add a test to `sim/test.c` for each parser or decoder change, and to `sim/content_test.c` for each change to the
  drawing of images.
- Do not add Bluetooth functions (pairing, removal of paired phones) to the touch menu. A person at the door can
  touch the screen.
- Do not trust data from Bluetooth or from flash. Check each length and each index before you use it.
- Do not weaken the pairing rules in `main/ble.c` (encrypted, authenticated RX; the pairing window).
- Write comments only for intent that the code cannot show.
- Keep the LVGL version in `main/idf_component.yml` and `sim/CMakeLists.txt` the same. Keep the LVGL features in
  `sdkconfig.defaults` and `sim/lv_conf.h` the same.

## Build and test

```sh
. ~/esp-idf/esp-idf_v6.0.1/export.sh && idf.py build    # firmware
cmake -S sim -B sim/build && cmake --build sim/build -j  # simulator and tests
sim/build/proto-test && sim/build/content-test          # parser, decoder and animation tests
SDL_VIDEODRIVER=offscreen sim/build/doormoji-sim --shot /tmp/s.ppm &   # headless simulator
```

The end-to-end test is in DoorMoji Studio: `DOORMOJI_SIM=127.0.0.1:7777 cargo test --test simulator`.

Before you finish a change, make sure that `idf.py build` has no warnings from `main/`, and that `proto-test`,
`content-test` and the end-to-end test pass.
