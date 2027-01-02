"""
Message: big letters in a drifting rainbow, each one bobbing on a wave,
over a few twinkling pixels. Short messages sit centered; long ones glide
across the sign.

Config:
  msg     the text (default "Hello from my desk!")
  colors  "rainbow" (default), "warm" or "cool"
"""

load("math.star", "math")
load("render.star", "render")

CHAR_W = 6          # 6x13 is monospaced
HOLD_FRAMES = 120   # short messages: ~6s at 50ms
PALETTES = {"rainbow": (0, 360), "warm": (340, 60), "cool": (160, 120)}

def hsv(h, s, v):
    h = h % 360
    c = v * s
    x = c * (1 - abs((h / 60.0) % 2 - 1))
    m = v - c
    r, g, b = [(c, x, 0), (x, c, 0), (0, c, x), (0, x, c), (x, 0, c), (c, 0, x)][int(h // 60) % 6]
    return "#" + "".join([hex2(int((c2 + m) * 255)) for c2 in (r, g, b)])

HEX = "0123456789abcdef"

def hex2(n):
    n = max(0, min(255, n))
    return HEX[n // 16] + HEX[n % 16]

def twinkles(t):
    """A few background pixels that fade in and out; deterministic so frames stay stable."""
    dots = []
    for k in range(6):
        phase = (t + k * 17) % 40
        if phase < 10:
            level = 30 + phase * 6 if phase < 5 else 90 - (phase - 5) * 12
            x = (k * 23 + (t // 40) * 11) % 64
            y = (k * 11 + (t // 40) * 7) % 32
            dots.append(render.Padding(pad = (x, y, 0, 0), child = render.Box(width = 1, height = 1, color = hsv(200, 0.2, level / 100.0))))
    return dots

def letters(msg, x0, t, hue0, span):
    out = []
    for i, ch in enumerate(msg.elems()):
        x = x0 + i * CHAR_W
        if x < -CHAR_W or x > 64 or ch == " ":
            continue
        y = 9 + int(math.round(2.0 * math.sin(t * 0.25 + i * 0.7)))
        hue = hue0 + (i * 28 + t * 6) % span if span == 360 else hue0 + span * (0.5 + 0.5 * math.sin(t * 0.12 + i * 0.5))
        out.append(render.Padding(pad = (x, y, 0, 0), child = render.Text(ch, font = "6x13", color = hsv(hue, 0.85, 1.0))))
    return out

def main(config):
    msg = config.get("msg", "Hello from my desk!").strip() or " "
    hue0, span = PALETTES.get(config.get("colors", "rainbow"), PALETTES["rainbow"])
    width = len(msg) * CHAR_W

    frames = []
    if width <= 62:
        x0 = (64 - width) // 2
        for t in range(HOLD_FRAMES):
            frames.append(render.Stack(children = twinkles(t) + letters(msg, x0, t, hue0, span)))
        delay = 50
    else:
        steps = width + 64   # glide in from the right, all the way off the left
        for t in range(steps):
            frames.append(render.Stack(children = twinkles(t) + letters(msg, 64 - t, t, hue0, span)))
        delay = 40

    return render.Root(delay = delay, show_full_animation = True, child = render.Animation(children = frames))
