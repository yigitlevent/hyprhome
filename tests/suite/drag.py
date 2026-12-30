"""Dragging a window to another screen's canvas moves it there for good, in
whatever order the canvases are closed. Screens of different sizes."""
from desk import *

BOXES = {"DP-1": (2560, 1080, 2560, 1440), "DP-2": (0, 1080, 2560, 1440),
         "HDMI-A-1": (5120, 182, 2560, 1440), "HDMI-A-2": (3200, 0, 1920, 1080)}
MONITORS = "\n".join(f'hl.monitor({{ output = "{n}", mode = "{w}x{h}@60", position = "{x}x{y}", scale = 1 }})'
                     for n, (x, y, w, h) in BOXES.items()) + '\nhl.monitor({ output = "WAYLAND-1", disabled = true })\n'
COLORS = {"left": RED, "main": BLUE, "right": GREEN}
HOME = {"left": "DP-2", "main": "DP-1", "right": "HDMI-A-1"}
MOVED = dict(HOME, main="DP-2")


def verify(what, home):
    opened, places, wrong = d.opened(), d.places(), []
    for name, screen in home.items():
        if places[name][0] != str(SCREENS.index(screen) + 1):
            wrong.append((name, "is on workspace", places[name][0]))
        if screen not in opened:
            fair = 80 / list(home.values()).count(screen)
            if places[name][3] or d.share(screen, COLORS[name]) < fair:
                wrong.append((name, "is not tiled and visible", places[name]))
        for other in BOXES:
            if other != screen and d.share(other, COLORS[name]):
                wrong.append((name, "is also drawn on", other))
    check(what, not wrong, (opened, wrong))


with Desk("drag", MONITORS) as d:
    for name, screen in HOME.items():
        d.open(name, SCREENS.index(screen) + 1, color=COLORS[name])
    spot = {n: (x + 900, y + 500) for n, (x, y, _, _) in BOXES.items()}
    for order in (["off all"], ["off DP-2", "off DP-1"], ["off DP-1", "off DP-2"], ["off HDMI-A-1", "off DP-2"]):
        d.cursor((3840, 1800))
        d.canvas("open all")
        d.drag(d.shown_at("main", "DP-1"), spot["DP-2"])
        verify("dragged to the left screen", MOVED)
        for action in order:
            d.canvas(action)
            verify(f"  then {action}", MOVED)
        d.canvas("off all")
        verify("  all closed", MOVED)
        for screen in ("DP-1", "DP-2"):
            d.canvas(f"open {screen}")
            verify(f"  canvas on {screen} only", MOVED)
            d.canvas(f"off {screen}")
        verify("  closed again", MOVED)
        d.canvas("open all")
        d.drag(d.shown_at("main", "DP-2", .1, .1), spot["DP-1"])
        verify("dragged back", HOME)
        d.canvas("off all")
        verify("  closed", HOME)
    check("still running", d.alive())
finish()
