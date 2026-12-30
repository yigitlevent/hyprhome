"""Tidy up and undo, the live tuner, Alt+Tab and clicking the minimap."""
from desk import *

SCREEN = "DP-1"

with Desk("keys") as d:
    for name in ("one", "two", "three"):
        d.open(name, 2, color=(BLUE if name == "one" else None))
    before = d.places()
    d.focus("one")
    d.canvas(f"open {SCREEN}")
    start = d.places()

    # ---- tidy and undo
    check("tidy up works", d.act("arrange", 1))
    tidied = d.places()
    check("tidy up moves the windows", not same(start, tidied), tidied)
    check("undo puts them back", d.act("undo", 1) and same(start, d.places()), d.places())
    check("redo tidies again", d.act("redo", 1) and same(tidied, d.places()), d.places())
    d.act("undo", 1)

    d.act("search")
    d.input("mods", CTRL, "key", "a", "mods", 0)
    time.sleep(1)
    check("Ctrl+A tidies while searching", not same(start, d.places()), d.places())
    d.input("mods", CTRL, "key", "z", "mods", 0)
    time.sleep(1)
    check("Ctrl+Z undoes it", same(start, d.places()), d.places())
    d.input("key", "Escape", "sleep", 200, "key", "Escape")
    time.sleep(.6)

    # ---- the tuner
    def tuned():
        for folder, _, files in os.walk(f"{d.dir}/config"):
            for name in files:
                with open(f"{folder}/{name}") as f:
                    text = f.read()
                if "canvas:grid_opacity" in text or "tuner" in text:
                    return text
        return ""

    check("the tuner opens", d.act("tune"))
    d.input("type", "zoomed", "sleep", 300, "key", "Right", "sleep", 200)
    time.sleep(.8)
    check("a changed setting is saved", "initial_zoom" in tuned(), tuned() or os.listdir(f"{d.dir}/config"))
    d.input("key", "Delete", "sleep", 200, "key", "Escape", "sleep", 200, "key", "Escape", "sleep", 200, "key", "Escape")
    time.sleep(.6)

    # ---- Alt+Tab
    d.focus("one")
    d.focus("three")
    time.sleep(.3)
    d.input("mods", ALT, "sleep", 60, "key", "Tab", "sleep", 500, "mods", 0)
    time.sleep(.8)
    check("Alt+Tab goes to the window before", d.focused() == "one", d.focused())
    d.input("mods", ALT, "sleep", 60, "key", "Tab", "sleep", 60, "mods", 0)
    time.sleep(.8)
    check("a quick Alt+Tab goes back", d.focused() == "three", d.focused())

    # ---- the minimap
    m = d.monitors[SCREEN]
    d.act("zoom out")
    view = d.camera(SCREEN)["view"]
    d.cursor((m["x"] + m["width"] - 60, m["y"] + m["height"] - 60))
    d.input("down", "sleep", 60, "up")
    time.sleep(1)
    moved = d.camera(SCREEN)["view"]
    check("a click on the minimap moves the view", moved[0] > view[0] + 50 and moved[1] > view[1] + 50, (view, moved))

    d.canvas("off all")
    check("the layout is untouched", same(before, d.places()), (before, d.places()))
    check("still running", d.alive())
finish()
