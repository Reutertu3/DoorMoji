# The DoorMoji reel

`make.sh` makes a video that shows the DoorMoji firmware and DoorMoji Studio: `out/reel-NN.mp4`, 1920 × 1080,
60 fps, about 85 s, with a contact sheet `out/reel-NN.jpg`. Each run adds a new number. The reels before it stay.

The text follows ASD-STE100 (Simplified Technical English).

```sh
tools/reel/make.sh             # record what is missing, then render
tools/reel/make.sh --record    # record the display and the app again, then render
python3 tools/reel/reel.py tools/reel/cache tools/reel/out tools/reel/cache/studio/assets/fonts --still 12.5
```

Needs: cmake, SDL2, cargo, ffmpeg, Xvfb, xdotool, python3 with numpy and Pillow, curl, git.

## Steps

1. **Tools.** `make.sh` clones DoorMoji Studio at a fixed tag (`STUDIO_TAG`) into `cache/studio` and builds the
   desktop app and the feeder (`feed/`). The feeder uses the encoders of that Studio version. It also builds the
   simulator.
2. **Device photo.** The front photo of the Guition JC8048W550 comes from the openHASP documentation. `make.sh`
   downloads it into `cache/`. It is not in the repository.
3. **Display recording** (`cache/display.mkv`, 70 s). The simulator records each frame (`--record`) with a clock
   that counts frames. The feeder sends the show of `feed/src/main.rs`: texts, emotes, a sequence with all
   transitions, effects. Then `touch.txt` opens the touch menu, types the PIN and a Wi-Fi password.
4. **App recording** (`cache/app.mkv` and `cache/device.mkv`, 21 s). The desktop app of DoorMoji Studio runs on a
   virtual X screen (Xvfb, never on the screen of the user) at phone size. xdotool clicks and types in it. The app
   sends to a second simulator that records too.
5. **Render.** `reel.py` puts the frames of the simulator into the screen of the device photo and the app frames
   into a phone. It adds the light of the screen on the wall, captions, touch marks and the link from the phone to
   the display. It reads the times of the content from the logs of the simulator (`rec MS TYPE`) and finds the
   transitions in the recording. Thus a change of the show changes the captions with it.

## Change the reel

| To change | Edit |
| --- | --- |
| The content on the display | `show()` in `feed/src/main.rs`, then `make.sh --record` |
| The touches on the display | `touch.txt` (`MS X Y HOLD_MS`, display pixels), then `make.sh --record` |
| The steps in the app | the app part of `make.sh` (points of the 420 × 860 window), then `make.sh --record` |
| Scenes, captions, colours | `SCENES`, `captions()` and `LAYOUT` in `reel.py`, then `make.sh` |

## Limits

- The reel has no sound.
- The phone in the reel is the desktop build of DoorMoji Studio at phone size, not a real phone. A real phone
  needs input injection that Android permits only with an extra developer setting.
- The app part is not exactly the same each time: the app runs in software rendering and can answer a click a
  little later. The captions follow the times of the simulator log.
