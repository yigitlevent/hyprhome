"""hyprctl hyprhome settings and set: for a bar that offers the same settings."""
from desk import *


def settings():
    return {s["key"]: s for s in json.loads(d.ctl("hyprhome", "settings"))}


def put(key, value):
    return d.ctl("hyprhome", "set", key, str(value))


def kept():
    try:
        with open(f"{d.config}/hyprhome-tuning.lua") as f:
            return f.read()
    except FileNotFoundError:
        return ""


with Desk("settings") as d:
    first = settings()
    check("every setting has a name, a page and an explanation", len(first) > 40 and all(s["name"] and s["section"] and s["about"] for s in first.values()), first)
    check("and a value it can have", all(s["min"] <= s["value"] <= s["max"] for s in first.values() if s["kind"] in ("number", "whole", "choice")), first)
    check("the state is still there", d.state()["screens"] == [], d.ctl("hyprhome"))

    for key, value in (("canvas:grid_size", 40), ("canvas:background_dim", 0.5), ("canvas:minimap_enabled", False), ("canvas:grid_style", 0),
                       ("navigator:accent", "#6f8fa8"), ("animation:speed", 2)):
        said, now = put(key, json.dumps(value).strip('"')), settings()[key]["value"]
        check(f"{key} is set without a canvas", said == "ok" and now == value and key in kept(), (said, now, kept()))
    put("canvas:grid_size", 99999)
    check("a value outside its range ends up inside", settings()["canvas:grid_size"]["value"] == 400, settings()["canvas:grid_size"])
    put("canvas:grid_size", 40)
    before = settings()
    wrong = [put("canvas:nothing", 1), put("canvas:grid_size", "big"), put("navigator:accent", "'\"]x"), put("canvas:minimap_enabled", "maybe"), d.ctl("hyprhome", "set"),
             d.ctl("hyprhome", "what")]
    check("mistakes are explained", all("no setting" in w or "expected" in w for w in wrong), wrong)
    check("and change nothing", settings() == before)

    d.ctl("reload")
    time.sleep(1.5)
    check("everything is still set after a reload", settings() == before, (before, settings()))

    d.open("a", 2)
    d.canvas("open DP-1")
    d.act("fit", 1)
    put("canvas:grid_style", 1)
    put("canvas:grid_opacity", 0)
    time.sleep(.5)
    bare = d.pixels("DP-1")[2]
    put("canvas:grid_opacity", 0.5)
    time.sleep(.5)
    check("a change shows right away", d.pixels("DP-1")[2] != bare)
    d.act("search")
    d.input("mods", CTRL, "key", "comma", "mods", 0, "sleep", 200)
    check("still running", d.alive())
finish()
