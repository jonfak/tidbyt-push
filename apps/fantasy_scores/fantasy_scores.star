"""
Fantasy basketball: your ESPN head-to-head matchup, live.

Config:
  data=@fantasy.json           scores published from the laptop by ./fantasy-update
                               (from the local ESPN connector); render-all inlines the file
  league_id, team_id, season   or: fetch from ESPN directly...
  espn_s2, swid                ...with login cookies (needed for private leagues)
  demo=true                    show sample data (for layout checks)
"""

load("cache.star", "cache")
load("encoding/json.star", "json")
load("http.star", "http")
load("render.star", "render")

API = "https://lm-api-reads.fantasy.espn.com/apis/v3/games/fba/seasons/%s/segments/0/leagues/%s?view=mTeam&view=mScoreboard&view=mStatus"

GREEN = "#3ddc84"
RED = "#ff5a4f"
DIM = "#8a8f98"

def fetch(cfg):
    if cfg.get("demo") == "true":
        return {"me": ("Fun Guys", "FUN", 839.0), "opp": ("bagel princess", "BAGL", 719.0), "period": 11}, None

    if cfg.get("data"):
        j = json.decode(cfg.get("data"))
        return {"me": (j["me"]["team"], "", float(j["me"]["score"])),
                "opp": (j["opponent"]["team"], "", float(j["opponent"]["score"])),
                "period": j.get("period", 0)}, None

    season, league, team = cfg.get("season", "2027"), cfg.get("league_id", ""), int(cfg.get("team_id", "0"))
    if not league or not team:
        return None, "Set league"
    key = "espn_%s_%s_%d" % (season, league, team)
    body = cache.get(key)
    if body == None:
        headers = {}
        if cfg.get("espn_s2") and cfg.get("swid"):
            headers["Cookie"] = "espn_s2=%s; SWID=%s" % (cfg.get("espn_s2"), cfg.get("swid"))
        resp = http.get(API % (season, league), headers = headers)
        if resp.status_code == 401:
            return None, "Login needed"
        if resp.status_code != 200:
            return None, "ESPN %d" % resp.status_code
        body = resp.body()
        cache.set(key, body, ttl_seconds = 120)
    d = json.decode(body)

    period = d["status"]["currentMatchupPeriod"]
    teams = {}
    for t in d.get("teams", []):
        name = t.get("name") or ("%s %s" % (t.get("location", ""), t.get("nickname", ""))).strip()
        teams[int(t["id"])] = (name, t.get("abbrev", name[:4].upper()))

    for m in d.get("schedule", []):
        if m.get("matchupPeriodId") != period or "away" not in m:
            continue
        h, a = m["home"], m["away"]
        if int(h["teamId"]) != team and int(a["teamId"]) != team:
            continue
        me, opp = (h, a) if int(h["teamId"]) == team else (a, h)

        def pts(side):
            live = side.get("totalPointsLive")
            return float(live if live != None else side.get("totalPoints", 0))

        mt, ot = teams.get(int(me["teamId"]), ("Me", "ME")), teams.get(int(opp["teamId"]), ("Them", "OPP"))
        return {"me": (mt[0], mt[1], pts(me)), "opp": (ot[0], ot[1], pts(opp)), "period": period}, None
    return None, "No matchup"

def fit(name, n):
    name = name.strip()
    return name if len(name) <= n else name[:n - 1].strip() + "."

def side(team, color):
    return render.Row(
        expanded = True,
        main_align = "space_between",
        cross_align = "center",
        children = [
            render.Text(fit(team[0], 8), font = "tom-thumb", color = "#ddd"),
            render.Text("%d" % int(team[2]), font = "6x10", color = color),
        ],
    )

def main(config):
    data, err = fetch(config)
    if err:
        return render.Root(child = render.Box(child = render.Column(
            cross_align = "center",
            children = [render.Text("Fantasy", color = DIM), render.Text(err, color = RED)],
        )))

    me, opp = data["me"], data["opp"]
    lead = me[2] - opp[2]
    total = me[2] + opp[2]
    share = 0.5 if total <= 0 else me[2] / total
    bar_me = max(1, min(63, int(64 * share)))

    return render.Root(child = render.Padding(pad = (1, 1, 1, 0), child = render.Column(
        expanded = True,
        main_align = "space_between",
        children = [
            side(me, GREEN if lead >= 0 else "#ffffff"),
            side(opp, RED if lead < 0 else "#ffffff"),
            render.Row(children = [
                render.Box(width = bar_me - 1, height = 2, color = GREEN if lead >= 0 else "#2d6b47"),
                render.Box(width = 62 - bar_me, height = 2, color = RED if lead < 0 else "#6b2d2a"),
            ]),
            render.Text(
                ("Up %d" % int(lead)) if lead > 0 else ("Down %d" % int(-lead)) if lead < 0 else "Tied",
                font = "tom-thumb",
                color = GREEN if lead > 0 else RED if lead < 0 else DIM,
            ),
        ],
    )))
