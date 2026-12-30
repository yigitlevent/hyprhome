"""Keys go to the window you are using, also on a normal screen with a canvas
beside it. There they do what they always do."""
from desk import *


def typed(key):
    """What the app on the normal screen gets when a key is pressed."""
    open(log, "w").close()
    d.input("key", key)
    time.sleep(.3)
    with open(log) as f:
        return f.read().split()


def press(mods, key, pause=.6):
    d.input("mods", mods, "sleep", 40, "key", key, "sleep", 40, "mods", 0)
    time.sleep(pause)


def go_to(name):
    """With the mouse, as you would."""
    d.cursor(d.shown_at(name, "DP-1") if name == "blue" else middle(d.windows()[name]))
    d.input("rel", 3, 3, "sleep", 60, "rel", 3, 3, "sleep", 60, "down", "sleep", 40, "up")
    time.sleep(.3)


with Desk("typing") as d:
    log = f"{d.dir}/events"
    d.open("red", 2, color=RED)
    d.open("blue", 2, color=BLUE)
    d.open("events", 1, f"python3 {APPS}/events.py {log}")
    d.open("other", 1)
    before = d.places()
    for screens in ("DP-1", "DP-1 and HDMI-A-2"):
        for screen in screens.split(" and "):
            d.canvas(f"open {screen}")
        go_to("blue")
        go_to("events")
        saw = [typed(key) for key in ("a", "b", "c")]
        check(f"typing beside a canvas, {screens}", saw == [["key", "a"], ["key", "b"], ["key", "c"]], saw)
        check("and the focus stays", d.focused() == "events", d.focused())
        d.focus("other")
        d.focus("events")
        saw = typed("a")
        check("after focusing it by name", saw == ["key", "a"] and d.focused() == "events", (saw, d.focused()))
        go_to("blue")
        saw = typed("a")
        check("on the canvas it goes to the window there", not saw and d.focused() == "blue", (saw, d.focused()))

    go_to("events")
    d.canvas("close HDMI-A-2")
    d.canvas("close DP-1")
    check("closing the canvases leaves the focus alone", d.focused() == "events" and typed("a") == ["key", "a"], d.focused())
    d.canvas("open DP-1")
    check("so does opening one", d.focused() == "events" and typed("a") == ["key", "a"], d.focused())

    press(SUPER, "t")
    check("SUPER + T floats a window there", d.windows()["events"]["floating"], d.places())
    press(SUPER, "t")
    check("and tiles it again", not d.windows()["events"]["floating"], d.places())
    d.focus("events")
    wide = d.windows()["events"]["size"]
    press(SUPER, "j")
    check("SUPER + J turns the split", d.windows()["events"]["size"] != wide, d.places())
    press(SUPER, "j")
    press(SUPER, "6")
    check("SUPER + 6 goes to another workspace there", d.query("activeworkspace")["name"] == "6" and d.query("activeworkspace")["monitor"] == "DP-2", d.query("activeworkspace"))
    press(SUPER, "1")
    check("and SUPER + 1 back", d.query("activeworkspace")["name"] == "1", d.query("activeworkspace"))
    check("the canvas is still open beside it", d.opened() == ["DP-1"], d.opened())
    d.focus("events")
    press(SUPER | CTRL, "f", 1.2)
    check("SUPER + CTRL + F finds on the screen you are on", sorted(d.opened()) == ["DP-1", "DP-2"] and d.state()["selected"] != "", d.state())
    d.input("key", "Escape", "sleep", 200, "key", "Escape")
    go_to("blue")
    press(SUPER, "j")
    press(SUPER, "6")
    check("on a canvas those keys still do nothing", d.query("activeworkspace")["name"] == "2", d.query("activeworkspace"))
    d.canvas("off all")
    check("the layout is as it was", same(before, d.places()), d.places())
    check("still running", d.alive())
finish()
