"""A canvas on one screen next to a normal, tiled one."""
from desk import *


def focus_under_pointer(names):
    """Rest the pointer on each window in turn; what gets focus."""
    seen = []
    for name in names:
        d.cursor(middle(d.windows()[name]))
        d.input("rel", 3, 3, "sleep", 60, "rel", 3, 3)
        seen.append(d.focused())
    return seen


with Desk("beside") as d:
    left, main = d.monitors["DP-2"], d.monitors["DP-1"]
    d.open("red", 2, color=RED)
    d.open("k", 2)
    d.open("p", 1)
    d.open("q", 1)
    d.canvas("open DP-1")

    d.move_to("red", left["x"] + 500, left["y"] + 300)
    check("a canvas window is not drawn on the other screen", d.share("DP-2", RED) == 0)
    d.cursor((left["x"] + 800, left["y"] + 500))
    d.input("rel", 2, 2)
    check("the pointer finds the normal window there", d.focused() in ("p", "q"), d.focused())
    d.input("down", "sleep", 40, "up")
    check("so does a click", d.focused() in ("p", "q"), d.focused())
    d.move_to("red", main["x"] + 300, main["y"] + 300)
    check("it is drawn on its own canvas", d.share("DP-1", RED) > 0)

    d.drag(middle(d.windows()["q"]), (left["x"] + left["width"] - 200, 500), (main["x"] + 900, 800))
    p = d.places()
    check("a normal window dragged into the canvas", p["q"][0] == "2" and p["q"][3], p)
    check("the one left behind fills the screen", p["p"][2][0] > 1800, p)
    x, y = d.shown_at("q", "DP-1")
    d.drag((x, y), (x + 150, y - 100))
    check("it moves on the canvas afterwards", d.places()["q"][1] != p["q"][1] and d.places()["q"][0] == "2", d.places())

    d.move_to("k", main["x"] - 100, main["y"] - 100)
    d.move_to("red", main["x"] + 1000, main["y"] - 100)
    d.move_to("q", main["x"] + 100, main["y"] + 500)
    d.drag(d.shown_at("k", "DP-1"), (main["x"] + 30, 500), (left["x"] + 1500, 500))
    p = d.places()
    check("a canvas window dragged out is tiled", p["k"][0] == "1" and not p["k"][3] and not p["p"][3], p)
    d.drag(d.shown_at("red", "DP-1"), (left["x"] + 1500, 500), (main["x"] + 900, 600))
    p = d.places()
    check("out and back in one drag stays on the canvas", p["red"][0] == "2" and p["red"][3], p)
    d.drag(middle(d.windows()["k"]), middle(d.windows()["p"]))
    now = d.places()
    check("normal windows can still be dragged", now["k"][0] == "1" and not now["k"][3] and now["k"] != p["k"], now)
    d.cursor((left["x"] + 400, 500))
    d.input("rel", 2, 2, "sleep", 50, "down", "sleep", 40, "up")
    check("nothing sticks to the pointer", d.places()["k"] == now["k"] and d.places()["p"] == now["p"], d.places())

    order = ["k", "p", "k"]
    seen = focus_under_pointer(order)
    check("focus follows the pointer beside a canvas", seen == order, seen)
    d.canvas("off all")
    seen = focus_under_pointer(order)
    check("and without one", seen == order, seen)
    p = d.places()
    check("closing tiles everything on its own screen",
          not any(v[3] for v in p.values()) and [p[n][0] for n in ("q", "red", "k", "p")] == ["2", "2", "1", "1"], p)
    d.canvas("open all")
    x, y = d.shown_at("q", "DP-1")
    d.drag((x, y), (x + 100, y + 50))
    d.canvas("off all")
    check("the same after using all canvases", same(p, d.places()), d.places())
    check("still running", d.alive())
finish()
