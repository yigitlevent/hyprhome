"""SUPER + arrows walk through the windows the same way with no canvas, with one
on the middle screen only, and with one on every screen."""
from desk import *

with Desk("arrows") as d:
    for name, ws in (("left", 1), ("one", 2), ("two", 2), ("right", 3)):
        d.open(name, ws)
    middle_two = sorted(("one", "two"), key=lambda name: d.windows()[name]["at"][0])

    def walk(start, key, steps):
        d.focus(start)
        time.sleep(.3)
        seen = []
        for _ in range(steps):
            d.input("mods", SUPER, "sleep", 60, "key", key, "sleep", 60, "mods", 0)
            time.sleep(.6)
            seen.append(d.focused())
        return seen

    for what, screens in (("no canvas", None), ("one canvas", "DP-1"), ("a canvas on every screen", "all")):
        if screens:
            d.canvas(f"open {screens}")
        seen = walk("left", "Right", 3)
        check(f"to the right, {what}", seen == [*middle_two, "right"], seen)
        seen = walk("right", "Left", 3)
        check(f"to the left, {what}", seen == [*middle_two[::-1], "left"], seen)
        if screens:
            d.canvas("off all")
    check("still running", d.alive())
finish()
