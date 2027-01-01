"""Clicks and scrolling over a window go to its app. Over empty space the
wheel zooms and a drag pans."""
from desk import *


def at(point):
    d.cursor(point)
    time.sleep(.1)
    d.input("rel", 1, 0, "sleep", 80)


def app_saw():
    time.sleep(.3)
    with open(log) as f:
        lines = f.read().split("\n")[:-1]
    open(log, "w").close()
    return lines


def slide(dx, dy):
    return ["rel", dx, dy, "sleep", 15] * 10


with Desk("input") as d:
    log = f"{d.dir}/events"
    d.open("events", 2, f"python3 {APPS}/events.py {log}")
    time.sleep(1)
    d.canvas("open DP-1")
    m = d.monitors["DP-1"]
    empty = m["x"] + 60, m["y"] + m["height"] - 120

    def zoom():
        return d.camera("DP-1")["zoom"]

    at(d.shown_at("events", "DP-1"))
    app_saw()
    d.input("down", "sleep", 60, "up")
    saw = app_saw()
    check("a click reaches the app", "press 1" in saw, saw)
    view = d.camera("DP-1")["view"]
    d.input("mdown", "sleep", 60, "mup", "sleep", 700, "mdown", "sleep", 60, *slide(6, 3), "mup")
    saw = app_saw()
    check("so do middle clicks and drags", saw == ["press 2", "release 2"] * 2 and d.camera("DP-1")["view"] == view, saw)
    at(d.shown_at("events", "DP-1"))
    z = zoom()
    d.input("wheel", 1, "sleep", 30, "wheel", 1)
    saw = app_saw()
    check("the wheel scrolls the app", "scroll" in saw and zoom() == z, (saw, zoom()))
    d.input("mods", CTRL, "wheel", -1, "sleep", 50, "mods", 0)
    time.sleep(.8)
    check("CTRL + wheel zooms instead", zoom() > z, zoom())

    at(empty)
    app_saw()
    z = zoom()
    d.input("wheel", 1)
    time.sleep(.5)
    out = zoom()
    d.input("wheel", -1, "sleep", 20, "wheel", -1)
    time.sleep(.6)
    check("the wheel over empty space zooms out and in", out < z < zoom(), (z, out, zoom()))
    if shutil.which("slurp"):
        z = zoom()
        cover = subprocess.Popen(["slurp"], env=d.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(.8)
        d.input("rel", 2, 2, "sleep", 60, "wheel", 1, "sleep", 20, "wheel", 1, "sleep", 400)
        check("over a menu or the bar it is for that", zoom() == z and cover.poll() is None, (z, zoom(), cover.poll()))
        cover.terminate()
        cover.wait(5)
        time.sleep(.3)
    else:
        print("SKIP the wheel over a menu, slurp is not installed")
    check("and the app gets none of it", not app_saw())
    d.input("wheel", 1, "sleep", 20, "wheel", 1)
    time.sleep(.5)

    d.input("mods", CTRL, *["wheel", -1, "sleep", 40] * 12, "mods", 0)
    time.sleep(.8)
    check("zooming in stops at the real size", zoom() == 1, zoom())
    d.act("fit")
    at(d.shown_at("events", "DP-1"))
    app_saw()
    d.input("mods", CTRL, *["wheel", -1, "sleep", 40] * 12, "mods", 0, "sleep", 600, "down", "sleep", 60, "up")
    saw = app_saw()
    check("where clicks reach the app too", zoom() == 1 and "press 1" in saw, (zoom(), saw))
    d.act("fit")

    at(empty)
    view, places = d.camera("DP-1")["view"], d.places()
    d.input("down", "sleep", 60, *slide(20, -10), "up")
    time.sleep(.6)
    now = d.camera("DP-1")["view"]
    check("dragging empty space pans", abs(now[0] - view[0]) > 100 and now[2] == view[2] and d.places() == places, (view, now))

    at(d.shown_at("events", "DP-1"))
    app_saw()
    before = d.places()["events"]
    d.input("down", "sleep", 60, *slide(10, 5), "up")
    saw = app_saw()
    check("a drag inside a window stays with the app", d.places()["events"] == before and "release 1" in saw, saw)
    at(d.shown_at("events", "DP-1"))
    app_saw()
    d.input("mods", ALT, "sleep", 60, "down", "sleep", 60, *slide(10, 5), "up", "sleep", 60, "mods", 0)
    saw = app_saw()
    check("so does ALT + drag", d.places()["events"] == before and "press 1" in saw and "release 1" in saw, saw)
    at(d.shown_at("events", "DP-1"))
    app_saw()
    view = d.camera("DP-1")["view"]
    d.input("mods", CTRL, "sleep", 60, "down", "sleep", 60, "up", "sleep", 60, "mods", 0)
    saw = app_saw()
    check("CTRL + click reaches the app", [s for s in saw if "press" in s or "release" in s] == ["press 1", "release 1"] and d.camera("DP-1")["view"] == view, saw)
    d.input("mods", CTRL, "sleep", 60, "down", "sleep", 60, *slide(20, -10), "sleep", 60, "up", "sleep", 60, "mods", 0)
    now = d.camera("DP-1")["view"]
    saw = app_saw()
    check("CTRL + drag over a window pans", abs(now[0] - view[0]) > 100 and now[2] == view[2] and d.places()["events"] == before, (view, now))
    check("without clicking in the app or releasing there", not any("press" in s or "release" in s for s in saw), saw)
    d.input("mods", CTRL, "sleep", 60, "down", "sleep", 60, *slide(-20, 10), "sleep", 60, "up", "sleep", 60, "mods", 0)
    at(d.shown_at("events", "DP-1"))
    app_saw()
    x, y = d.shown_at("events", "DP-1")
    d.drag((x, y), (x + 144, y + 72))
    check("SUPER + drag moves the window", d.places()["events"][1] != before[1], d.places())
    check("without clicking in the app", not any("press" in s for s in app_saw()))
    size = d.places()["events"][2]
    at(d.shown_at("events", "DP-1", .8, .8))
    d.input("mods", SUPER, "sleep", 80, "rdown", "sleep", 80, *slide(12, 7), "sleep", 80, "rup", "sleep", 50, "mods", 0)
    time.sleep(.4)
    check("SUPER + right-drag resizes it", d.places()["events"][2] != size, d.places())

    def off_grid(*edges):
        return [e for e in edges if min(e % 30, 30 - e % 30) > 1]

    _, (left, top), (w, h), _ = d.places()["events"]
    check("the dragged edges are on the grid", not off_grid(left + w, top + h), d.places())
    at(d.shown_at("events", "DP-1", .2, .2))
    d.input("mods", SUPER, "sleep", 80, "rdown", "sleep", 80, *slide(-9, -6), "sleep", 80, "rup", "sleep", 50, "mods", 0)
    time.sleep(.4)
    _, (x, y), (w2, h2), _ = d.places()["events"]
    check("from the other corner too", (x, y) != (left, top) and not off_grid(x, y), d.places())
    check("and the opposite corner stays", abs(x + w2 - left - w) < 2 and abs(y + h2 - top - h) < 2, d.places())
    d.ctl("eval", "hl.config({ plugin = { hyprhome = { canvas = { snap_enabled = false } } } })")
    at(d.shown_at("events", "DP-1", .8, .8))
    d.input("mods", SUPER, "sleep", 80, "rdown", "sleep", 80, *slide(-2.7, -1.9), "sleep", 80, "rup", "sleep", 50, "mods", 0)
    time.sleep(.4)
    _, (x, y), (w, h), _ = d.places()["events"]
    check("without snapping any size will do", off_grid(x + w, y + h), d.places())
    d.canvas("off all")
    check("it is tiled after closing", not d.places()["events"][3])
    check("still running", d.alive())
finish()
