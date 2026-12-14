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
- Keep `main/proto.c`, `main/content.c`, `main/menu.c`, `main/pin.c`, `main/web.c`, `main/seq.c`,
  `main/player.c`, `main/demo.c`, `main/effect.c`, `main/preset.c` and `main/calib.c` free of ESP-IDF calls. The simulator (`sim/`) compiles them on
  the computer. The platform supplies `dm_inflate`, the `menu_platform` and `web_platform` functions and the
  `dm_seq_store` of the sequence.
- Put the values that a user can change before the build into `main/config.h`.
- A protocol change has four parts: `main/proto.c`, `src/proto.rs` of DoorMoji Studio, the tests of the two, and
  PROTOCOL.md. Do them in one change.
- The transitions in `main/seq.c` follow `sequence::transition` in `src/sequence.rs` of DoorMoji Studio. Change the
  two together.
- The effects in `main/effect.c` follow `src/effects.rs` of DoorMoji Studio. Change the two together; the checksum
  test in `sim/test.c` and in `src/effects.rs` must have the same value.
- Add a test to `sim/test.c` for each parser, decoder, PIN, web API, sequence or transition change, and to
  `sim/content_test.c` for each change to the drawing of images or to the player.
- Put Bluetooth and Wi-Fi functions of the touch menu (pairing, removal of paired phones, PIN, Wi-Fi) only on the
  Settings page behind the PIN. A person at the door can touch the screen.
- Each `/api/` route of `main/web.c` except `login` must have a valid session and the `X-DoorMoji` header. Add a
  test to `sim/test.c` for each new route.
- Do not trust data from Bluetooth or from flash. Check each length and each index before you use it.
- Do not weaken the pairing rules in `main/ble.c` (encrypted, authenticated RX; the pairing window).
- Write comments only for intent that the code cannot show.
- Keep the LVGL version in `main/idf_component.yml` and `sim/CMakeLists.txt` the same. Keep the LVGL features in
  `sdkconfig.defaults` and `sim/lv_conf.h` the same.

## Build and test

```sh
source ~/.espressif/tools/activate_idf_v6.2-beta1.sh && idf.py build    # firmware (ESP-IDF 6.2-beta1, EIM)
cmake -S sim -B sim/build && cmake --build sim/build -j  # simulator and tests
sim/build/proto-test && sim/build/content-test          # parser, decoder and animation tests
SDL_VIDEODRIVER=offscreen sim/build/doormoji-sim --shot /tmp/s.ppm &   # headless simulator
```

The end-to-end test is in DoorMoji Studio: `DOORMOJI_SIM=127.0.0.1:7777 cargo test --test simulator`.

Before you finish a change, make sure that `idf.py build` has no warnings from `main/`, and that `proto-test`,
`content-test` and the end-to-end test pass.
