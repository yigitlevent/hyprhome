"""The pointer leaves a canvas for another screen and comes back: the windows
there still get the focus, the clicks and the keyboard."""
from desk import *

BUTTONS = {"left": ("down", "up"), "right": ("rdown", "rup"), "middle": ("mdown", "mup")}


def onto(name):
    d.cursor(d.shown_at(name, "DP-1") if name in ("one", "two") else middle(d.windows()[name]))
    d.input("rel", 2, 2, "sleep", 60, "rel", 3, 1, "sleep", 150)


def hold_and_leave(name, to, press, release):
    """Press a button on a window and let it go over one on another screen."""
    onto(name)
    d.input(press, "sleep", 80)
    d.cursor(middle(d.windows()[to]))
    d.input("rel", 3, 3, "sleep", 80, release, "sleep", 150)


def hover(names):
    seen = []
    for name in names:
        onto(name)
        seen.append(d.focused())
    return seen


with Desk("leaving", "hl.config({ input = { follow_mouse = 1 } })") as d:
    # One mouse for the whole test, so a held button stays held between steps.
    mouse = subprocess.Popen([f"{TOOLS}/vpointer", "1280", "720", "-"], env=d.env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def use_mouse(*commands):
        mouse.stdin.write(" ".join(map(str, commands)) + "\n")
        mouse.stdin.flush()
        assert mouse.stdout.readline() == "done\n"
    d.input = use_mouse
    m = d.monitors["DP-1"]
    d.open("one", 2)
    d.open("two", 2)
    d.open("side", 3)
    d.canvas("open DP-1")
    d.move_to("one", m["x"] + 100, m["y"] + 100)
    d.focus("two")
    d.act("fit", 1)
    order = ["one", "two", "one"]
    check("focus follows the pointer", hover(order) == order)

    for name, (press, release) in BUTTONS.items():
        hold_and_leave("two", "side", press, release)
        seen = hover(order)
        check(f"and after letting the {name} button go on another screen", seen == order, seen)
        hold_and_leave("two", "side", press, release)
        onto("one")
        d.input("down", "sleep", 60, "up", "sleep", 200)
        check("  a click is for the window under it", d.focused() == "one", d.focused())

    for name in ("one", "two"):
        seen = hover([name, "side", name, "side", name])
        check(f"from {name} to another screen and back", seen == [name, "side", name, "side", name], seen)
    hold_and_leave("two", "side", "down", "up")
    seen = hover(["two"])
    check("also when a button was let go there", seen == ["two"], seen)

    # Another canvas there
    d.canvas("open HDMI-A-2")
    onto_side = d.shown_at("side", "HDMI-A-2")
    onto("two")
    d.input("down", "sleep", 80)
    d.cursor(onto_side)
    d.input("rel", 3, 3, "sleep", 80, "up", "sleep", 150, "rel", 3, 3, "sleep", 150)
    check("onto another canvas", d.focused() == "side", d.focused())
    seen = hover(["two", "one", "two"])
    check("and back from it", seen == ["two", "one", "two"], seen)
    check("still running", d.alive())
    mouse.stdin.close()
finish()
