"""Opening and closing canvases leaves the tiled layout exactly as it was."""
from desk import *

with Desk("layout") as d:
    d.open("a", 2)
    d.split("a", "r", "b", 2, 0.7)
    d.split("b", "d", "c", 2, 1.3)
    d.split("a", "d", "d", 2, 0.8)
    d.open("e", 1)
    d.split("e", "r", "f", 1)
    d.split("f", "r", "g", 1)
    d.open("m", 3)
    d.open("n", 3)
    d.open("o", 4)
    before = d.places()

    d.canvas("open all")
    check("every window floats on a canvas", all(p[3] for p in d.places().values()), d.places())
    d.canvas("off all")
    check("all screens", same(before, d.places()), d.places())
    d.canvas("open DP-1")
    d.canvas("off DP-1")
    check("one screen", same(before, d.places()), d.places())

    d.canvas("open all")
    d.canvas("off DP-1")
    now = d.places("abcd")
    check("closing one of them", same({k: before[k] for k in now}, now), now)
    check("the others stay open", all(p[3] for p in d.places("efgmno").values()), d.places())
    d.canvas("open DP-1")
    d.canvas("off all")
    check("reopening it, then closing all", same(before, d.places()), d.places())

    steady = True
    for _ in range(6):
        d.canvas("open all")
        d.canvas("off all")
        steady &= same(before, d.places())
    check("six more times", steady, d.places())

    d.canvas("open all")
    d.close("c")
    d.open("z", 2)
    d.canvas("off all")
    now = d.places("abdz")
    check("windows opened and closed on the canvas", not any(p[3] for p in now.values()), now)
    d.canvas("open all")
    d.canvas("off all")
    check("and that layout is kept too", same(now, d.places("abdz")), d.places())
    check("still running", d.alive())
finish()
