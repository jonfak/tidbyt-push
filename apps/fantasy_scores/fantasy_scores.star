"""
Fantasy basketball: your ESPN head-to-head matchup as an arena scoreboard.

On each pass the scores count up from last night's totals to the live score,
the tug-of-war marker slides to where the matchup stands, then a LIVE light
blinks while it holds.

Config:
  data=@fantasy.json   scores published from the laptop by ./fantasy-update
                       (render-all inlines the file). Shape:
                       {"period": 11,
                        "me":       {"team": "Fun Guys", "score": 1098, "yesterday": 839},
                        "opponent": {"team": "bagel princess", "score": 969, "yesterday": 719}}
  demo=true            sample data, for layout checks
"""

load("encoding/json.star", "json")
load("render.star", "render")

GREEN = "#2bd47d"
GREEN_DK = "#0f4d2e"
RED = "#ff5247"
RED_DK = "#5a1b17"
GOLD = "#ffc53d"
DIM = "#5d6670"
WHITE = "#ffffff"

COUNT_FRAMES = 14   # scores count up over ~1.4s
HOLD_FRAMES = 56    # then hold ~5.6s (the sign loops it to fill its time)

def abbrev(name):
    """'Fun Guys' -> 'FUN', 'bagel princess' -> 'BGL': short words as-is, long ones by consonants."""
    words = [w for w in name.strip().split(" ") if w]
    if not words:
        return "???"
    w = words[0].upper()
    if len(w) <= 4:
        return w
    skel = w[0] + "".join([c for c in w[1:].elems() if c not in "AEIOU"])
    return (skel if len(skel) >= 3 else w)[:4]

def ease(t):
    """Ease-out: fast start, gentle landing."""
    return 1 - (1 - t) * (1 - t) * (1 - t)

def tile(text, fg, bg):
    return render.Box(width = 21, height = 10, color = bg, child = render.Text(text, font = "tb-8", color = fg))

def team_row(name, score, winning, mine):
    fg = GREEN if mine else RED
    bg = GREEN_DK if mine else RED_DK
    return render.Row(
        expanded = True,
        main_align = "space_between",
        cross_align = "center",
        children = [
            tile(abbrev(name), fg, bg),
            render.Text("%d" % score, font = "6x10", color = fg if winning else WHITE),
        ],
    )

def tug_bar(share, glow):
    """62px rope: green (you) from the left, red (them) from the right, a gold knot where it stands."""
    knot = max(1, min(59, int(60 * share)))
    return render.Row(children = [
        render.Box(width = knot, height = 3, color = GREEN),
        render.Box(width = 2, height = 3, color = GOLD if glow else WHITE),
        render.Box(width = 60 - knot, height = 3, color = RED),
    ])

def footer(lead, tonight, live_on):
    left = ("UP %d" % lead) if lead > 0 else ("DOWN %d" % -lead) if lead < 0 else "TIED"
    return render.Row(
        expanded = True,
        main_align = "space_between",
        cross_align = "center",
        children = [
            render.Text(left, font = "tom-thumb", color = GREEN if lead > 0 else RED if lead < 0 else GOLD),
            render.Row(cross_align = "center", children = [
                render.Text("+%d" % tonight, font = "tom-thumb", color = DIM) if tonight > 0 else render.Box(width = 1, height = 1),
                render.Box(width = 2, height = 1),
                render.Circle(diameter = 3, color = RED if live_on else "#3a0d0a"),
            ]),
        ],
    )

def frame(d, t, live_on, glow):
    me, opp = d["me"], d["opponent"]
    k = ease(t)
    ms = int(me["y"] + (me["s"] - me["y"]) * k)
    os = int(opp["y"] + (opp["s"] - opp["y"]) * k)
    total = ms + os
    share = 0.5 if total <= 0 else 0.5 + (ms / total - 0.5) * k   # marker slides out from the middle
    return render.Padding(pad = (1, 1, 1, 0), child = render.Column(
        expanded = True,
        main_align = "space_between",
        children = [
            team_row(me["team"], ms, ms >= os, True),
            team_row(opp["team"], os, os > ms, False),
            tug_bar(share, glow),
            footer(int(me["s"] - opp["s"]), int(me["s"] - me["y"]), live_on),
        ],
    ))

def load_data(config):
    if config.get("demo") == "true":
        raw = {"me": {"team": "Fun Guys", "score": 1098, "yesterday": 839},
               "opponent": {"team": "bagel princess", "score": 969, "yesterday": 719}}
    elif config.get("data"):
        raw = json.decode(config.get("data"))
    else:
        return None

    def side(x):
        s = float(x.get("score", 0))
        return {"team": x.get("team", "?"), "s": s, "y": float(x.get("yesterday", s))}

    return {"me": side(raw["me"]), "opponent": side(raw["opponent"])}

def main(config):
    d = load_data(config)
    if d == None:
        return render.Root(child = render.Box(child = render.Text("No scores", color = RED)))

    frames = []
    for i in range(COUNT_FRAMES):
        frames.append(frame(d, (i + 1) / COUNT_FRAMES, False, False))
    for i in range(HOLD_FRAMES):
        frames.append(frame(d, 1.0, (i // 5) % 2 == 0, (i // 3) % 2 == 0))

    return render.Root(delay = 100, show_full_animation = True, child = render.Animation(children = frames))
