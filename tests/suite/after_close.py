"""Closing a window: the view goes to the next one, or stays where it is with
follow_on_close off, and typing never goes to a window out of sight."""
from desk import *


def follow(on):
    return f"hl.config({{ plugin = {{ hyprhome = {{ canvas = {{ follow_on_close = {on} }} }} }} }})"


def view():
    return d.camera("DP-1")["view"]


with Desk("after_close") as d:
    m = d.monitors["DP-1"]
    spots = {"left": (100, 100), "right": (1000, 100), "gone": (100, 700), "far": (5000, 100)}
    empty = (m["x"] + 1000, m["y"] + 900)

    def setup(order, pointer):
        """The windows, focused in this order, with the view on all but "far"."""
        for name in order:
            if name not in d.windows():
                d.open(name, 2)
            d.do(f"hl.dsp.window.resize({{ x = 600, y = 400, {d.target(name)} }})")
            d.move_to(name, m["x"] + spots[name][0], m["y"] + spots[name][1])
        d.cursor(empty)
        for name in order:
            d.focus(name)
            time.sleep(.5)
        d.focus(order[-1])
        time.sleep(1)
        d.cursor(d.shown_at(pointer, "DP-1") if pointer else empty)
        time.sleep(.3)
        d.focus(order[-1])
        time.sleep(.5)

    d.canvas("open DP-1")
    setup(["left", "right", "far", "gone"], None)
    before = view()
    d.close("gone")
    time.sleep(1)
    check("by default the view goes to the next window", d.focused() == "far" and view() != before, (d.focused(), before, view()))

    d.ctl("eval", follow("false"))
    setup(["left", "right", "far", "gone"], None)
    before = view()
    d.close("gone")
    time.sleep(1)
    check("off: the view stays, the last used window in view is focused", d.focused() == "right" and view() == before, (d.focused(), before, view()))

    setup(["left", "right", "far", "gone"], "left")
    before = view()
    d.close("gone")
    time.sleep(1)
    check("off: the window under the pointer is focused", d.focused() == "left" and view() == before, (d.focused(), before, view()))

    d.close("left")
    d.close("right")
    setup(["far", "gone"], None)
    before = view()
    d.close("gone")
    time.sleep(1)
    check("off: with no window in view, none is focused", d.focused() is None and view() == before, (d.focused(), before, view()))
    d.open("elsewhere", 1)
    time.sleep(.6)
    check("and it stays that way", d.focused() is None and view() == before, (d.focused(), before, view()))
    d.focus("far")
    time.sleep(1)
    check("going to a window still moves the view", d.focused() == "far" and view() != before, (d.focused(), view()))
    d.canvas("off all")
    check("still running", d.alive())
finish()
