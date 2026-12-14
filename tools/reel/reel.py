#!/usr/bin/env python3
"""Renders the DoorMoji reel from the recordings of make.sh.

    python3 reel.py CACHE OUT FONTS [--from S --to S] [--still S]

CACHE has display.mkv (+ display.log), device.mkv, app.mkv (+ app_touch.txt), front.png and emotes/. The reel goes to
OUT/reel-NN.mp4 with the next free number NN, and a contact sheet OUT/reel-NN.jpg. --still S writes one frame as
OUT/still.png. --from/--to render a part only.
"""
import math
import os
import re
import subprocess
import sys
from functools import lru_cache
from multiprocessing import Pool

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H, FPS = 1920, 1080, 60
NIGHT = (18, 19, 14)
INK = (243, 236, 220)
MUTED = (154, 149, 132)
RUST = (184, 74, 40)

CACHE, OUT, FONTS = sys.argv[1:4]

# The screen of the device in front.png (openHASP), and the part of the photo that is the device.
PHOTO_CROP = (60, 220, 740, 640)
SCREEN = (135 - 60, 254 - 220, 669 - 60, 577 - 220)
HI = 3  # the photo is enlarged once by this factor; each frame scales down from it


def ease(t, p=3):
    t = min(max(t, 0.0), 1.0)
    return 1 - (1 - t) ** p


def ease_io(t):
    t = min(max(t, 0.0), 1.0)
    return 4 * t ** 3 if t < 0.5 else 1 - (-2 * t + 2) ** 3 / 2


def lerp(a, b, t):
    return a + (b - a) * t


# --- Cues from the recordings ---------------------------------------------------------------------------------

def rec_times(log):
    """(ms, type) of each message that the simulator got."""
    out = []
    for line in open(log):
        m = re.match(r"rec (\d+) (\d+)", line)
        if m:
            out.append((int(m[1]) / 1000, int(m[2])))
    return out


A = rec_times(os.path.join(CACHE, "display.log"))
B = rec_times(os.path.join(CACHE, "device.log"))
TEXTS = [t for t, k in A if k == 1]
EMOTE0 = [t for t, k in A if k == 2][0]
SEQ = [t for t, k in A if k == 7][0]  # SEQ_END: the sequence starts
FX = [t for t, k in A if k == 8]
B_SEND = [t for t, k in B if k in (1, 2, 8)]

def transitions(start, length, count):
    """Start times of the transitions of the sequence in display.mkv: runs of frames that change, found at low
    resolution. The player adds a little time per step, so times from the plan drift."""
    raw = subprocess.run(["ffmpeg", "-v", "error", "-ss", f"{start}", "-t", f"{length}", "-i",
                          os.path.join(CACHE, "display.mkv"), "-vf", f"fps={FPS},scale=80:48", "-f", "rawvideo",
                          "-pix_fmt", "gray", "-"], capture_output=True, check=True).stdout
    f = np.frombuffer(raw, np.uint8).reshape(-1, 48, 80).astype(np.int16)
    # LVGL draws each 33 ms: in 60 fps only about each 3rd frame changes. A gap of 0.5 s ends a transition.
    moving = np.where(np.abs(np.diff(f, axis=0)).mean((1, 2)) > 0.3)[0]
    out, last = [], -FPS
    for i in moving:
        if i - last > FPS // 2:
            out.append(start + (i + 1) / FPS)
        last = i
    return out[:count]


SEQ_T = transitions(SEQ + 0.8, 15.5, 6)

APP_TOUCH = [tuple(map(float, l.split())) for l in open(os.path.join(CACHE, "app_touch.txt")) if l.strip()]
DISPLAY_TOUCH = [tuple(map(float, l.split())) for l in open(os.path.join(os.path.dirname(__file__) or ".", "touch.txt")) if l.strip()]

# --- Scenes: (name, length s, source of the display, its start s) ---------------------------------------------
HOLD, TRANS = 1.6, 0.7
SCENES = [
    ("intro", 5.0, "display", 0.0),
    ("app", 18.0, "device", 0.5),
    ("text", 8.6, "display", TEXTS[0] - 0.6),
    ("emotes", 6.6, "display", EMOTE0 - 0.3),
    ("sequence", HOLD + 6 * (HOLD + TRANS) + 0.6, "display", SEQ - 0.3),
    ("effects", FX[3] - FX[0] + 0.0, "display", FX[0] - 0.4),
    ("menu", 14.6, "display", 54.7),
    ("outro", 6.0, "display", FX[3] + 0.5),
]
START = {}
_t = 0.0
for name, length, _, _ in SCENES:
    START[name] = _t
    _t += length
TOTAL = _t


def scene_at(t):
    for s in SCENES:
        if t < START[s[0]] + s[1]:
            return s
    return SCENES[-1]


# --- Assets ---------------------------------------------------------------------------------------------------

@lru_cache(None)
def font(name, size):
    return ImageFont.truetype(os.path.join(FONTS, name), size)


BOLD, REG, MONO = "B612-Bold.ttf", "B612-Regular.ttf", "B612Mono-Regular.ttf"


@lru_cache(None)
def device_hi():
    """The device of the photo, enlarged, with the white background made transparent."""
    photo = Image.open(os.path.join(CACHE, "front.png")).convert("RGB").crop(PHOTO_CROP)
    a = np.asarray(photo).astype(np.float32)
    # White: the background around the board and the mounting holes in it (the photo shows white through them).
    white = Image.fromarray(((a.min(2) > 222) * 255).astype(np.uint8)).copy()  # copy: floodfill needs its own pixels
    bg = np.asarray(white) > 0
    # Next to white, a pixel is part board, part white: its alpha comes from how white it is, and the white is
    # taken out of its colour (a matte against white). No white rim on the dark background.
    edge = np.asarray(Image.fromarray(bg.astype(np.uint8) * 255).filter(ImageFilter.MaxFilter(5))) > 0
    alpha = np.where(bg, 0.0, 1.0)
    soft = np.clip((190 - a.min(2)) / 120, 0, 1)
    alpha = np.where(edge & ~bg, soft, alpha)
    rgb = np.clip((a - (1 - alpha[..., None]) * 255) / np.maximum(alpha[..., None], 1e-3), 0, 255)
    # A little darker and deeper than the product photo, for a dark scene.
    rgb = 255 * (rgb / 255) ** 1.18
    size = (photo.width * HI, photo.height * HI)
    out = Image.fromarray(rgb.astype(np.uint8)).resize(size, Image.LANCZOS).filter(ImageFilter.UnsharpMask(2, 50, 2))
    big_alpha = Image.fromarray((alpha * 255).astype(np.uint8)).resize(size, Image.BICUBIC)
    # A rim light on the top and left edges: the black board stays apart from the night background.
    al = np.asarray(big_alpha).astype(np.float32) / 255
    shifted = np.zeros_like(al)
    shifted[2 * HI:, 2 * HI:] = al[: -2 * HI, : -2 * HI]
    rim = np.clip(al - shifted, 0, 1)[..., None] * 0.45
    px = np.asarray(out).astype(np.float32)
    px = px * (1 - rim) + np.array([150, 148, 136], np.float32) * rim
    out = Image.fromarray(px.astype(np.uint8)).convert("RGBA")
    out.putalpha(big_alpha)
    return out


@lru_cache(64)
def device_at(width):
    """The device and its shadow, `width` pixels wide (cached by size)."""
    hi = device_hi()
    h = round(hi.height * width / hi.width)
    dev = hi.resize((width, h), Image.LANCZOS)
    pad = int(width * 0.12)
    shadow = Image.new("L", (width + 2 * pad, h + 2 * pad), 0)
    shadow.paste(dev.getchannel("A").point(lambda v: v * 0.75), (pad, pad + int(width * 0.025)))
    shadow = shadow.filter(ImageFilter.GaussianBlur(width * 0.03))
    return dev, shadow, pad


@lru_cache(None)
def sheen(w, h):
    """Glass: a soft diagonal reflection on the screen."""
    y, x = np.mgrid[0:h, 0:w]
    d = (x / w * 0.65 + y / h * 0.35)
    a = np.clip(1 - np.abs(d - 0.28) / 0.22, 0, 1) ** 2 * 16 + np.clip(0.18 - d, 0, 1) * 30
    out = np.zeros((h, w, 4), np.uint8)
    out[..., :3] = 255
    out[..., 3] = a.astype(np.uint8)
    return Image.fromarray(out, "RGBA")


@lru_cache(None)
def background():
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    r = np.hypot((x - W * 0.62) / W, (y - H * 0.5) / H)
    v = np.clip(1.0 - r * 0.9, 0, 1)
    base = np.array(NIGHT, np.float32)
    img = base * (0.55 + 0.6 * v[..., None])
    return img


@lru_cache(None)
def grain(i):
    rng = np.random.default_rng(i)
    return rng.normal(0, 2.2, (H, W, 1)).astype(np.float32)


@lru_cache(None)
def emotes():
    d = os.path.join(CACHE, "emotes")
    return [Image.open(os.path.join(d, f)).convert("RGBA") for f in sorted(os.listdir(d))]


@lru_cache(None)
def emote_wall():
    """All emotes in a grid, 6x enlarged, for the back of the emote scene."""
    ems, s, gap, cols = emotes(), 96, 40, 16
    rows = math.ceil(len(ems) / cols) + 1
    wall = Image.new("RGBA", (cols * (s + gap), rows * (s + gap)), (0, 0, 0, 0))
    for i, e in enumerate(ems + ems[: cols]):
        r, c = divmod(i, cols)
        wall.alpha_composite(e.resize((s, s), Image.NEAREST), (c * (s + gap) + (r % 2) * (s + gap) // 2, r * (s + gap)))
    return wall


@lru_cache(None)
def phone_body(sw, sh):
    """A plain phone around a screen of sw x sh pixels. Returns (image, screen offset, screen mask)."""
    k, bez = 2, 16
    w, h = sw + 2 * bez, sh + 2 * bez
    big = Image.new("RGBA", (w * k, h * k), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    d.rounded_rectangle((0, 0, w * k - 1, h * k - 1), 64 * k, fill=(58, 58, 54, 255))
    d.rounded_rectangle((2 * k, 2 * k, (w - 2) * k - 1, (h - 2) * k - 1), 62 * k, fill=(20, 20, 18, 255))
    body = big.resize((w, h), Image.LANCZOS)
    m = Image.new("L", (sw * k, sh * k), 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, sw * k - 1, sh * k - 1), 48 * k, fill=255)
    return body, (bez, bez), m.resize((sw, sh), Image.LANCZOS)


@lru_cache(512)
def text_img(text, name, size, color):
    f = font(name, size)
    lines = text.split("\n")
    lh = int(size * 1.18)
    wmax = max(int(f.getlength(l)) for l in lines) + 4
    img = Image.new("RGBA", (wmax, lh * len(lines) + int(size * 0.12)), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    for i, l in enumerate(lines):
        d.text((0, i * lh), l, font=f, fill=color + (255,))
    return img


# --- Video sources --------------------------------------------------------------------------------------------

class Reader:
    """Frames of a video from a start time, one after the other, at 60 fps."""

    def __init__(self, path, start, size):
        self.size, self.start, self.index, self.frame = size, start, -1, None
        self.p = subprocess.Popen(
            ["ffmpeg", "-v", "error", "-ss", f"{max(start, 0):.4f}", "-i", path, "-vf", f"fps={FPS}",
             "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

    def at(self, t):
        want = max(0, round((t - self.start) * FPS))
        n = self.size[0] * self.size[1] * 3
        while self.index < want:
            b = self.p.stdout.read(n)
            if len(b) < n:
                break
            self.frame, self.index = b, self.index + 1
        return Image.frombuffer("RGB", self.size, self.frame) if self.frame else Image.new("RGB", self.size)

    def close(self):
        self.p.kill()


SOURCES = {"display": ("display.mkv", (800, 480)), "device": ("device.mkv", (800, 480)),
           "app": ("app.mkv", (840, 1720))}
_readers = {}


def source(key, scene, t_src):
    """The frame of a source at its time t_src; one reader per scene and source."""
    r = _readers.get((key, scene))
    if r is None:
        for k in [k for k in _readers if k[0] == key]:
            _readers.pop(k).close()
        path, size = SOURCES[key]
        r = _readers[(key, scene)] = Reader(os.path.join(CACHE, path), t_src, size)
    return r.at(t_src)


# --- Layout ---------------------------------------------------------------------------------------------------
# The device: (centre x, centre y, width) for each scene; it moves between them at the start of a scene.

LAYOUT = {
    "intro": (1275, 560, 1120), "app": (1330, 610, 980), "text": (1275, 560, 1120), "emotes": (1275, 560, 1120),
    "sequence": (1275, 560, 1120), "effects": (1275, 560, 1120), "menu": (1275, 560, 1120),
    "outro": (960, 440, 900),
}
MOVE = 0.9


def device_place(t):
    name, *_ = scene_at(t)
    i = [s[0] for s in SCENES].index(name)
    cur = LAYOUT[name]
    if i == 0:
        # The device rises into place.
        k = ease(t / 1.6, 4)
        return cur[0], cur[1] + (1 - k) * 160, cur[2] * lerp(0.94, 1, k)
    prev = LAYOUT[SCENES[i - 1][0]]
    k = ease_io((t - START[name]) / MOVE)
    return tuple(lerp(p, c, k) for p, c in zip(prev, cur))


def screen_rect(cx, cy, width):
    dw = width
    dh = device_hi().height * width / device_hi().width
    s = width / (PHOTO_CROP[2] - PHOTO_CROP[0])
    x0, y0 = cx - dw / 2, cy - dh / 2
    return (x0 + SCREEN[0] * s, y0 + SCREEN[1] * s, x0 + SCREEN[2] * s, y0 + SCREEN[3] * s)


# --- Captions -------------------------------------------------------------------------------------------------
# (scene, from s, to s, text, font, size, colour, x, y); times in the scene. A caption rises out of its baseline.

L, TOP = 110, 330


def captions():
    c = []
    S = lambda n: START[n]
    c += [("intro", 0.5, 5.0, "DoorMoji", BOLD, 118, INK, L, 340),
          ("intro", 1.1, 5.0, "A 5-inch display\nfor your door.", REG, 46, INK, L, 500),
          ("intro", 1.7, 5.0, "Open firmware for the\nGuition JC8048W550", MONO, 24, MUTED, L, 660)]
    b0 = SCENES[1][3]
    send1 = B_SEND[0] - b0 if B_SEND else 7.5
    c += [("app", 0.6, send1 + 0.4, "Write it on your phone.", BOLD, 58, INK, 860, 120),
          ("app", send1 + 0.7, 10.9, "It shows at the door.", BOLD, 58, INK, 860, 120),
          ("app", 11.2, 17.5, "Or start from an emote.", BOLD, 58, INK, 860, 120),
          ("app", 0.9, 17.5, "DoorMoji Studio sends over\nBluetooth LE or Wi-Fi.", REG, 30, MUTED, 860, 205)]
    scroll = TEXTS[3] - SCENES[2][3] if len(TEXTS) > 3 else 6.0
    c += [("text", 0.3, scroll - 0.2, "Any text,\n8 to 480 px tall.", BOLD, 60, INK, L, 120),
          ("text", scroll, 8.6, "Long text scrolls\nin one line.", BOLD, 60, INK, L, 120)]
    c += [("emotes", 0.3, 6.6, "132 pixel emotes.", BOLD, 60, INK, L, 120),
          ("emotes", 0.7, 6.6, "Small images grow by whole numbers,\nso each pixel stays sharp.", REG, 30, MUTED, L, 210)]
    c += [("sequence", 0.3, 99, "Sequences of\nup to 64 screens.", BOLD, 60, INK, L, 120),
          ("sequence", 0.7, 99, "Seven transitions. The display\nplays them from flash.", REG, 30, MUTED, L, 290)]
    c += [("effects", 0.2, 99, "Effects, drawn live.", BOLD, 60, INK, L, 120),
          ("effects", 0.6, 99, "Two at a time, above text or pixel art.", REG, 30, MUTED, L, 210)]
    pin, wifi = 58.0 - SCENES[6][3], 61.2 - SCENES[6][3]
    c += [("menu", 0.3, pin, "A touch menu\nat the door.", BOLD, 60, INK, L, 120),
          ("menu", pin + 0.2, wifi, "Settings stay\nbehind a PIN.", BOLD, 60, INK, L, 120),
          ("menu", wifi + 0.2, 99, "Wi-Fi, set up\non the screen.", BOLD, 60, INK, L, 120)]
    return c


CAPTIONS = captions()


def draw_caption(frame, img, t_in, t_out, t, x, y):
    if t < t_in or t > t_out + 0.35:
        return
    k_in = ease((t - t_in) / 0.55, 4)
    k_out = ease((t - t_out) / 0.35, 2) if t > t_out else 0.0
    # Rise out of a hidden baseline: the visible window stays, the text moves up into it.
    dy = int((1 - k_in) * img.height * 0.55) - int(k_out * 18)
    a = (1 - k_out) * min(1.0, k_in * 1.6)
    crop = img.crop((0, -dy, img.width, img.height - dy)) if dy >= 0 else img
    if a < 1:
        crop = crop.copy()
        crop.putalpha(crop.getchannel("A").point(lambda v: int(v * a)))
    frame.alpha_composite(crop, (x, y + max(dy, 0) * 0))


def chip(frame, text, x, y, a):
    if a <= 0:
        return
    f = font(MONO, 30)
    w, h = int(f.getlength(text)) + 84, 64
    img = Image.new("RGBA", (w * 2, h * 2), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle((0, 0, w * 2 - 1, h * 2 - 1), h, fill=(34, 35, 29, 235), outline=(74, 74, 63, 255), width=2)
    d.ellipse((44, h - 14, 72, h + 14), fill=RUST + (255,))
    img = img.resize((w, h), Image.LANCZOS)
    ImageDraw.Draw(img).text((56, 13), text, font=f, fill=INK + (255,))
    if a < 1:
        img.putalpha(img.getchannel("A").point(lambda v: int(v * a)))
    frame.alpha_composite(img, (int(x), int(y)))


# --- Touch ----------------------------------------------------------------------------------------------------

def ripple(frame, x, y, age, hold, scale=1.0):
    """A touch: a dot while the finger is down, a ring that grows after."""
    if age < 0 or age > hold + 0.6:
        return
    k = 2
    r0 = 26 * scale
    size = int(r0 * 5)
    img = Image.new("RGBA", (size * k, size * k), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    c = size * k / 2
    if age <= hold:
        a = ease(age / 0.12)
        d.ellipse((c - r0 * k, c - r0 * k, c + r0 * k, c + r0 * k), fill=(255, 255, 255, int(120 * a)))
        if hold > 0.5:  # a long press: a ring that fills
            p = min(age / hold, 1)
            rr = r0 * 1.7 * k
            d.arc((c - rr, c - rr, c + rr, c + rr), -90, -90 + 360 * p, fill=INK + (230,), width=int(5 * scale * k))
    else:
        q = (age - hold) / 0.6
        rr = (r0 + q * r0 * 1.4) * k
        d.ellipse((c - rr, c - rr, c + rr, c + rr), outline=(255, 255, 255, int(170 * (1 - q))), width=int(4 * k))
    img = img.resize((size, size), Image.LANCZOS)
    frame.alpha_composite(img, (int(x - size / 2), int(y - size / 2)))


# --- One frame ------------------------------------------------------------------------------------------------

def render(fi):
    t = fi / FPS
    name, length, src, src0 = scene_at(t)
    ts = t - START[name]  # time in the scene

    img = background().copy()
    cx, cy, dw = device_place(t)
    dw = int(round(dw / 2) * 2)
    x0s, y0s, x1s, y1s = screen_rect(cx, cy, dw)
    content = source(src, name, src0 + ts)

    # The light of the screen on the wall: the content, small, blurred and added.
    q = 8
    glow = Image.new("RGB", (W // q, H // q))
    sw, sh = int((x1s - x0s) / q), int((y1s - y0s) / q)
    glow.paste(content.resize((max(sw, 1), max(sh, 1)), Image.BOX), (int(x0s / q), int(y0s / q)))
    glow = glow.filter(ImageFilter.GaussianBlur(15)).resize((W, H), Image.BILINEAR)
    fade_in = ease(t / 1.2)
    fade_out = 1 - ease((t - (TOTAL - 0.8)) / 0.8)
    img += np.asarray(glow, np.float32) * 1.25 * fade_in
    img = np.clip(img + grain(fi % 6), 0, 255).astype(np.uint8)
    frame = Image.fromarray(img).convert("RGBA")

    # The emote wall behind the device.
    if name == "emotes":
        a = min(ease(ts / 0.8), 1 - ease((ts - length + 0.6) / 0.6))
        wall = emote_wall()
        off = int(ts * 30)
        part = wall.crop((0, off, W, off + H))
        # Faint, and fading out towards the captions on the left.
        ramp = np.clip((np.arange(W, dtype=np.float32) - 380) / 640, 0.06, 1) * 0.13 * a
        part.putalpha(Image.fromarray((np.asarray(part.getchannel("A")) * ramp[None, :]).astype(np.uint8)))
        frame.alpha_composite(part, (0, 0))

    # The device.
    dev, shadow, pad = device_at(dw)
    dx, dy = int(cx - dev.width / 2), int(cy - dev.height / 2)
    frame.paste((0, 0, 0), (dx - pad, dy - pad), shadow)
    frame.alpha_composite(dev, (dx, dy))
    rw, rh = int(round(x1s - x0s)), int(round(y1s - y0s))
    frame.paste(content.resize((rw, rh), Image.LANCZOS), (int(round(x0s)), int(round(y0s))))
    frame.alpha_composite(sheen(rw, rh), (int(round(x0s)), int(round(y0s))))

    # The phone in the app scene.
    if name == "app":
        sw, sh = 410, 840
        body, (bx, by), mask = phone_body(sw, sh)
        k_in = ease(ts / 0.9, 4)
        k_out = ease((ts - (length - 0.7)) / 0.7, 3)
        px = int(lerp(-500, 330, k_in) - k_out * 900)
        py = (H - body.height) // 2 + 20
        app = source("app", "app", src0 + ts).resize((sw, sh), Image.LANCZOS)
        frame.alpha_composite(body, (px, py))
        frame.paste(app, (px + bx, py + by), mask)
        for at, x, y, hold in APP_TOUCH:
            ripple(frame, px + bx + x * sw / 840, py + by + y * sh / 1720, src0 + ts - at / 1000, hold / 1000)
        # The link: dots from the phone to the display after each Send.
        for send in B_SEND:
            age = src0 + ts - send + 0.45
            if 0 <= age <= 0.9:
                a0 = (px + body.width + 10, py + body.height * 0.72)
                a1 = (x0s - 10, (y0s + y1s) / 2)
                d = ImageDraw.Draw(frame)
                for j in range(7):
                    p = (age / 0.6) - j * 0.07
                    if 0 <= p <= 1:
                        pe = ease_io(p)
                        x = lerp(a0[0], a1[0], pe)
                        y = lerp(a0[1], a1[1], pe) - math.sin(pe * math.pi) * 90
                        r = 7 - j * 0.6
                        d.ellipse((x - r, y - r, x + r, y + r), fill=RUST + (int(255 * (1 - j / 7)),))

    # Touches on the display.
    if name == "menu":
        sc = (x1s - x0s) / 800
        for at, x, y, hold in DISPLAY_TOUCH:
            ripple(frame, x0s + x * sc, y0s + y * sc, src0 + ts - at / 1000, hold / 1000, 1.1)

    # Transition and effect names.
    if name == "sequence":
        names = ["Fade", "Slide", "Flip clock", "Flip disc", "Dissolve", "Blinds"]
        tseq = src0 + ts - SEQ
        for i, n in enumerate(names):
            if i >= len(SEQ_T):
                break
            t0 = SEQ_T[i] - SEQ - 0.15
            t1 = (SEQ_T[i + 1] - SEQ - 0.15) if i + 1 < len(SEQ_T) else t0 + HOLD + TRANS
            if t0 <= tseq < t1:
                a = min(ease((tseq - t0) / 0.3), 1 - ease((tseq - t1 + 0.25) / 0.25))
                chip(frame, n, L, 420, a)
    if name == "effects":
        names = ["Snow + fairy lights", "Fireworks + sparkle", "Sparkle"]
        for i, n in enumerate(names):
            t0 = FX[i] - src0 + 0.1
            t1 = (FX[i + 1] - src0) if i + 1 < len(FX) else length
            if t0 <= ts < t1:
                a = min(ease((ts - t0) / 0.3), 1 - ease((ts - t1 + 0.25) / 0.25))
                chip(frame, n, L, 290, a)

    for sc_name, t_in, t_out, text, fname, size, color, x, y in CAPTIONS:
        if sc_name == name:
            draw_caption(frame, text_img(text, fname, size, color), t_in, min(t_out, length - 0.35), ts, x, y)

    if name == "outro":
        lock = [("DoorMoji", BOLD, 96, INK, 0.3, 735), ("Firmware 0.1.0 and DoorMoji Studio 0.4.0", REG, 32, INK, 0.6, 862),
                ("github.com/Reutertu3/DoorMoji", MONO, 26, MUTED, 0.9, 918)]
        for text, fname, size, color, t_in, y in lock:
            im = text_img(text, fname, size, color)
            draw_caption(frame, im, t_in, 99, ts, (W - im.width) // 2, y)

    out = frame.convert("RGB")
    if fade_out < 1 or t < 0.4:
        a = min(fade_out, ease(t / 0.4))
        out = Image.fromarray((np.asarray(out, np.float32) * a).astype(np.uint8))
    return out


def render_part(args):
    first, last, path = args
    enc = subprocess.Popen(
        ["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{W}x{H}", "-r", str(FPS),
         "-i", "-", "-c:v", "libx264", "-preset", "slow", "-crf", "14", "-pix_fmt", "yuv420p", "-profile:v", "high",
         "-x264-params", "keyint=120", path], stdin=subprocess.PIPE)
    for fi in range(first, last):
        enc.stdin.write(render(fi).tobytes())
    enc.stdin.close()
    enc.wait()
    for r in _readers.values():
        r.close()
    return path


def main():
    args = sys.argv[4:]
    if "--still" in args:
        t = float(args[args.index("--still") + 1])
        render(int(t * FPS)).save(os.path.join(OUT, "still.png"))
        return
    t0 = float(args[args.index("--from") + 1]) if "--from" in args else 0
    t1 = float(args[args.index("--to") + 1]) if "--to" in args else TOTAL
    first, last = int(t0 * FPS), int(t1 * FPS)
    n = max(1, min(os.cpu_count() or 4, 8))
    # Parts start at scene starts where possible, so that each part opens few readers.
    step = math.ceil((last - first) / n)
    parts = [(a, min(a + step, last), os.path.join(OUT, f".part{i}.mp4")) for i, a in enumerate(range(first, last, step))]
    with Pool(n) as pool:
        done = pool.map(render_part, parts)
    num = 1 + max([int(m[1]) for f in os.listdir(OUT) if (m := re.match(r"reel-(\d+)\.mp4$", f))] or [0])
    out = os.path.join(OUT, f"reel-{num:02d}.mp4")
    lst = os.path.join(OUT, ".parts.txt")
    open(lst, "w").write("".join(f"file '{os.path.abspath(p)}'\n" for p in done))
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "concat", "-safe", "0", "-i", lst, "-c", "copy",
                    "-movflags", "+faststart", out], check=True)
    for p in done + [lst]:
        os.remove(p)
    # A contact sheet: one frame each 4 s.
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", out, "-vf", "fps=1/4,scale=480:-1,tile=4x6", "-frames:v", "1",
                    out[:-4] + ".jpg"], check=True)
    print(f"{out}: {t1 - t0:.1f} s")


if __name__ == "__main__":
    main()
