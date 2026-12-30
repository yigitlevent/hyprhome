"""Focusing a window by name, as docks and window switchers do: the canvas goes
to it, and the focus stays on the screen it is seen on."""
from desk import *

LUA = 'hl.config({ animations = { enabled = true } })'

with Desk("focus", LUA) as d:
    m = d.monitors["DP-1"]

    def focused_screen():
        return next(s["name"] for s in d.query("monitors") if s["focused"])

    def seen(name):
        x, y = d.shown_at(name, "DP-1")
        return m["x"] < x < m["x"] + m["width"] and m["y"] < y < m["y"] + m["height"]

    d.open("near", 2)
    d.open("far", 2)
    for screens in ("DP-1", "all"):
        d.canvas(f"open {screens}")
        d.move_to("near", m["x"] + 100, m["y"] + 60)
        d.move_to("far", m["x"] + 2300, m["y"] + 300)  # Hyprland has it on the next monitor
        for name in ("near", "far", "near", "far"):
            d.focus(name)
            time.sleep(.6)
            check(f"[{screens}] {name}: focused, in view, on its screen", d.focused() == name and seen(name) and focused_screen() == "DP-1",
                  (d.focused(), seen(name), focused_screen()))
        d.open("new", 2, command=None)
        check(f"[{screens}] a new window opens on this canvas", d.places()["new"][0] == "2", d.places())
        d.close("new")
        # The focus passing over a window must not leave the camera there.
        d.focus("near")
        time.sleep(.8)
        for name in ("far", "near"):
            d.do(f"hl.dsp.focus({{ {d.target(name)} }})")
        time.sleep(.8)
        check(f"[{screens}] over one window to another: that one is in view", d.focused() == "near" and seen("near"), (d.focused(), d.camera("DP-1")))
        d.canvas("off all")
    check("still running", d.alive())
finish()
