"""Fullscreen and "fill the screen" on a canvas."""
from desk import *


def fullscreen(name, action):
    d.do(f"hl.dsp.window.fullscreen({{ mode = 'fullscreen', action = '{action}', {d.target(name)} }})")
    time.sleep(1)


with Desk("fullscreen") as d:
    d.open("red", 2, color=RED)
    d.open("blue", 2, color=BLUE)
    d.open("green", 1, color=GREEN)
    before = d.places()

    d.canvas("open all")
    fullscreen("red", "set")
    check("it covers its screen", d.share("DP-1", RED) > 98, f"{d.share('DP-1', RED)}%")
    check("the other screens keep their canvas", "DP-2" in d.opened() and d.places()["green"][3], d.state())
    fullscreen("red", "unset")
    check("leaving it shows the other windows again", d.share("DP-1", RED) < 90, f"{d.share('DP-1', RED)}%")
    d.canvas("off all")
    check("and the layout is as it was", same(before, d.places()), d.places())

    fullscreen("red", "set")
    d.canvas("open DP-1")
    check("a canvas opens over a fullscreen window", "DP-1" in d.opened(), d.state())
    d.canvas("off all")
    if d.windows()["red"]["fullscreen"]:
        fullscreen("red", "unset")
    check("nothing is lost by that", same(before, d.places()), d.places())

    d.canvas("open DP-1")
    fullscreen("green", "set")
    check("fullscreen beside a canvas", d.share("DP-2", GREEN) > 98 and "DP-1" in d.opened(), d.state())
    fullscreen("green", "unset")

    d.focus("blue")
    size = d.places()["blue"][2]
    d.act("fill", 1)
    big = d.places()["blue"][2]
    check("fill makes a window as big as the screen", big[0] > 1800 and big[1] > 950, big)
    d.focus("blue")
    d.act("fill", 1)
    check("again puts it back", all(abs(a - b) <= 2 for a, b in zip(d.places()["blue"][2], size)), (size, d.places()["blue"]))
    d.canvas("off all")
    check("and the layout is as it was", same(before, d.places()), d.places())
    check("still running", d.alive())
finish()
