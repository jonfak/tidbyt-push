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
HOLD_FRAMES = 36    # hold the scoreboard ~3.6s
SLIDE_FRAMES = 5    # slide over to tonight's stars
STARS_FRAMES = 40   # hold the stars ~4s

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

def team_row(name, score, winning, mine, record):
    fg = GREEN if mine else RED
    bg = GREEN_DK if mine else RED_DK
    return render.Row(
        expanded = True,
        main_align = "space_between",
        cross_align = "center",
        children = [
            render.Row(cross_align = "center", children = [
                tile(abbrev(name), fg, bg),
                render.Box(width = 2, height = 1),
                render.Text(record, font = "tom-thumb", color = DIM),
            ]),
            render.Text("%d" % score, font = "6x10", color = fg if winning else WHITE),
        ],
    )

def last_name(full):
    parts = [w for w in full.split(" ") if w]
    n = parts[-1] if parts else full
    if n in ("Jr.", "Sr.", "II", "III", "IV") and len(parts) > 2:
        n = parts[-2]
    return n.upper()[:9]

def star_row(p, mine):
    return render.Row(expanded = True, main_align = "space_between", cross_align = "center", children = [
        render.Row(cross_align = "center", children = [
            render.Box(width = 2, height = 5, color = GREEN if mine else RED),
            render.Box(width = 2, height = 1),
            render.Text(last_name(p["name"]), font = "tom-thumb", color = WHITE),
        ]),
        render.Text("%d" % int(p["points"] + 0.5), font = "tom-thumb", color = GREEN if mine else RED),
    ])

def stars_card(d, sparkle):
    """Tonight's best on each side: your top two (green) and theirs (red)."""
    mine = d["me"]["top"][:2]
    theirs = d["opponent"]["top"][:4 - len(mine)] if len(mine) else d["opponent"]["top"][:3]
    rows = [star_row(p, True) for p in mine] + [star_row(p, False) for p in theirs]
    return render.Padding(pad = (1, 0, 1, 0), child = render.Column(children = [
        render.Row(expanded = True, main_align = "space_between", children = [
            render.Text("TOP TONIGHT", font = "tom-thumb", color = GOLD),
            render.Text("*", font = "tom-thumb", color = GOLD if sparkle else DIM),
        ]),
        render.Box(width = 62, height = 1, color = "#3a3320"),
        render.Column(children = rows),
    ]))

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
            team_row(me["team"], ms, ms >= os, True, me["rec"]),
            team_row(opp["team"], os, os > ms, False, opp["rec"]),
            tug_bar(share, glow),
            footer(int(me["s"] - opp["s"]), int(me["s"] - me["y"]), live_on),
        ],
    ))

def load_data(config):
    if config.get("demo") == "true":
        raw = {"me": {"team": "Fun Guys", "score": 1098, "yesterday": 839, "record": "9-4",
                      "top": [{"name": "Nikola Jokic", "points": 71.5}, {"name": "Jaren Jackson Jr.", "points": 44}]},
               "opponent": {"team": "bagel princess", "score": 969, "yesterday": 719, "record": "7-6",
                            "top": [{"name": "Luka Doncic", "points": 63}, {"name": "Tyrese Haliburton", "points": 38.5}]}}
    elif config.get("data"):
        raw = json.decode(config.get("data"))
    else:
        return None

    def side(x):
        s = float(x.get("score", 0))
        rec = x.get("record", "")
        if type(rec) == "dict":
            rec = "%d-%d" % (rec.get("wins", 0), rec.get("losses", 0))
        top = [p for p in (x.get("top") or []) if p.get("name")]
        return {"team": x.get("team", "?"), "s": s, "y": float(x.get("yesterday", s)), "rec": rec, "top": top}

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

    if d["me"]["top"] or d["opponent"]["top"]:
        board = frame(d, 1.0, True, False)
        for f in range(1, SLIDE_FRAMES + 1):
            off = int(64 * ease(f / SLIDE_FRAMES))
            frames.append(render.Stack(children = [
                render.Padding(pad = (-off, 0, 0, 0), child = board),
                render.Padding(pad = (64 - off, 0, 0, 0), child = stars_card(d, False)),
            ]))
        for i in range(STARS_FRAMES):
            frames.append(stars_card(d, (i // 4) % 2 == 0))
    else:
        for i in range(STARS_FRAMES):
            frames.append(frame(d, 1.0, (i // 5) % 2 == 0, (i // 3) % 2 == 0))

    return render.Root(delay = 100, show_full_animation = True, child = render.Animation(children = frames))
