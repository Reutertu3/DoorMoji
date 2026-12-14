#!/usr/bin/env bash
# Makes the DoorMoji reel: out/reel-NN.mp4 (1920 x 1080, 60 fps). Each run keeps the reels before it.
#
#   tools/reel/make.sh             # record what is missing, then render
#   tools/reel/make.sh --record    # record the display and the app again, then render
#
# Needs: cmake, SDL2, cargo, ffmpeg, Xvfb, xdotool, python3 with numpy and Pillow, curl, git.
# README.md in this folder tells what each step does.
set -euo pipefail
cd "$(dirname "$0")"
REEL=$PWD FW=$(cd ../.. && pwd) C=$PWD/cache
STUDIO_TAG=v0.4.0
PHOTO=https://www.openhasp.com/0.7.0/hardware/guition/images/front.png
mkdir -p "$C" out
[ "${1:-}" = --record ] && rm -f "$C/display.mkv" "$C/app.mkv" "$C/device.mkv"

# --- Tools: DoorMoji Studio at a fixed tag, the feeder, the simulator ------------------------------------------
[ -d "$C/studio" ] || git -c advice.detachedHead=false clone -q --depth 1 --branch $STUDIO_TAG \
    https://github.com/Reutertu3/DoorMoji_Studio.git "$C/studio"
export CARGO_TARGET_DIR=$C/target
(cd "$C/studio" && cargo build -q --release --features desktop --bin doormoji-studio)
(cd feed && cargo build -q --release)
cmake -S "$FW/sim" -B "$FW/sim/build" > /dev/null && cmake --build "$FW/sim/build" -j > /dev/null
SIM=$FW/sim/build/doormoji-sim APP=$C/target/release/doormoji-studio FEED=$C/target/release/reel-feed
[ -f "$C/front.png" ] || curl -sfLo "$C/front.png" "$PHOTO"
[ -d "$C/emotes" ] || "$FEED" --emotes "$C/emotes" > /dev/null

# --- The display: the show of the feeder, then the touch menu (touch.txt) -------------------------------------
if [ ! -f "$C/display.mkv" ]; then
    echo "Recording the display (70 s)"
    rm -f "$C"/a.*
    SDL_VIDEODRIVER=offscreen "$SIM" --store "$C/a.bin" --settings "$C/a.set" --sequence "$C/a.seq" \
        --port 7790 --web-port 8790 --record "$C/display.mkv" --length 70000 --touch touch.txt > "$C/display.log" &
    sim=$!
    until grep -q "simulator on" "$C/display.log"; do sleep 0.02; done
    "$FEED" 127.0.0.1:7790 > "$C/feed.log"
    wait $sim
fi

# --- The app: DoorMoji Studio (desktop, phone size) on a virtual screen, connected to a second simulator --------
if [ ! -f "$C/app.mkv" ]; then
    echo "Recording the app (21 s)"
    rm -f "$C"/b.* "$C/app_touch.txt"
    rm -rf "$C/appcfg" && mkdir -p "$C/appcfg"
    Xvfb :91 -screen 0 840x1720x24 -nolisten tcp > /dev/null 2>&1 &
    xvfb=$!
    trap 'kill $xvfb 2> /dev/null || true' EXIT
    export DISPLAY=:91
    sleep 1
    # X11 only, never the Wayland session of the user. Scale 2: the 420 x 860 window at 840 x 1720 pixels.
    env -u WAYLAND_DISPLAY WINIT_UNIX_BACKEND=x11 WINIT_X11_SCALE_FACTOR=2 XDG_CONFIG_HOME="$C/appcfg" \
        "$APP" > "$C/app.log" 2>&1 &
    app=$!
    # No window manager: the keyboard goes to the window only after windowfocus.
    xdotool search --sync --name "DoorMoji Studio" windowfocus > /dev/null
    sleep 2
    SDL_VIDEODRIVER=offscreen "$SIM" --store "$C/b.bin" --settings "$C/b.set" --sequence "$C/b.seq" \
        --port 7777 --web-port 8791 --record "$C/device.mkv" --length 21000 > "$C/device.log" &
    sim=$!
    ffmpeg -v error -y -f x11grab -draw_mouse 0 -framerate 60 -video_size 840x1720 -i :91 -t 21 \
        -c:v libx264rgb -crf 0 -preset ultrafast "$C/app.mkv" &
    rec=$!
    t0=$(date +%s%N)
    at() {
        local d=$(((t0 + $1 * 1000000 - $(date +%s%N)) / 1000))
        [ $d -le 0 ] || sleep "$(printf '%d.%06d' $((d / 1000000)) $((d % 1000000)))"
    }
    # Times in ms from the start of the recording; positions in points of the 420 x 860 window.
    tap() { at "$1"; xdotool mousemove $(($2 * 2)) $(($3 * 2)) click 1; echo "$1 $(($2 * 2)) $(($3 * 2)) 120" >> "$C/app_touch.txt"; }
    wheel() { at "$1"; xdotool mousemove 420 1040; for _ in $(seq "$3"); do xdotool click "$2"; sleep 0.03; done; }
    tap 700 365 23                                   # Connect
    tap 1600 207 403                                 # the text field
    at 1900; xdotool key ctrl+a; xdotool type --delay 120 "Party at 8!"
    wheel 5000 5 8
    tap 5600 200 652                                 # Effects
    wheel 6200 5 8
    tap 7000 164 614                                 # New Year
    tap 8000 285 773                                 # Send
    tap 11000 160 337                                # Pixel
    wheel 11700 4 30
    tap 12700 149 605                                # Retro games
    wheel 13500 5 6
    tap 14500 247 425                                # the treasure chest
    tap 15800 285 773                                # Send
    wait $rec $sim
    kill $app
fi

# --- The reel --------------------------------------------------------------------------------------------------
python3 reel.py "$C" out "$FW/tools/reel/cache/studio/assets/fonts"
