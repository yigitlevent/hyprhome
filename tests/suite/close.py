"""Closing canvases one after another, quickly or slowly, in any order: every
window is visible on its own screen again."""
from desk import *

COLORS = {"left": RED, "main": BLUE, "right": GREEN}
HOME = {"left": "DP-2", "main": "DP-1", "right": "HDMI-A-1"}


def visible(what):
    opened, places, wrong = d.opened(), d.places(), []
    for name, screen in HOME.items():
        share = d.share(screen, COLORS[name])
        if not (share > 3 if screen in opened else share > 80 and not places[name][3]):
            wrong.append((name, places[name], f"{share}% visible"))
    if wrong:
        check(what, False, (opened, wrong))
    return not wrong


def pointer_on(screen):
    m = d.monitors[screen]
    d.cursor((m["x"] + 900, m["y"] + 500))


with Desk("close") as d:
    for name, screen in HOME.items():
        d.open(name, SCREENS.index(screen) + 1, color=COLORS[name])
    for first in SCREENS:
        for pause in (.05, 1.2):
            good = True
            d.canvas("open all")
            for screen in [first] + [s for s in SCREENS if s != first]:
                pointer_on(screen)
                d.canvas(f"off {screen}", pause)
                if pause > 1:
                    good &= visible(f"closing {screen}, starting from {first}")
            d.canvas("off all")
            check(f"{'slowly' if pause > 1 else 'quickly'}, starting from {first}", good & visible("all closed"))
    for screen in SCREENS[:2]:
        pointer_on(screen)
        good = True
        for action in ("toggle", "toggle", "toggle all", "toggle", "open DP-1", "off all"):
            d.canvas(action)
            good &= visible(f"{action} with the pointer on {screen}")
        check(f"toggling with the pointer on {screen}", good)
    check("still running", d.alive())
finish()
