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

    # A window dragged far to the side of its canvas is still the nearest one on
    # that screen, although Hyprland has it past the next screen.
    m = d.monitors["DP-1"]
    d.open("under", 4)
    for screens in ("DP-1", "all"):
        d.canvas(f"open {screens}")
        for name, x in zip(middle_two, (300, 2100)):
            d.move_to(name, m["x"] + x, m["y"] + 300)
        seen = walk("right", "Left", 3)
        check(f"to the left past a window moved far away, {screens}", seen == [*middle_two[::-1], "left"], seen)
        seen = walk("left", "Right", 4)
        check(f"and to the right, {screens}", seen == [*middle_two, "right", "under"], seen)
        d.canvas("off all")
    d.close(middle_two[0])
    d.close(middle_two[1])
    d.canvas("open DP-1")
    d.focus("left")
    d.input("mods", SUPER, "sleep", 60, "key", "Right", "sleep", 60, "mods", 0)
    time.sleep(.5)
    check("an empty canvas is not skipped", next(m["name"] for m in d.query("monitors") if m["focused"]) == "DP-1")
    d.input("mods", SUPER, "sleep", 60, "key", "Right", "sleep", 60, "mods", 0)
    time.sleep(.5)
    check("and can be left again", d.focused() == "right", d.focused())
    check("still running", d.alive())
finish()
