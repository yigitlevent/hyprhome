"""Moving windows between canvases and plain workspaces from a script."""
from desk import *


def at(workspace, floating, *names):
    p = d.places()
    return all(p[n][0] == workspace and p[n][3] == floating for n in names)


def rehome(name, workspace):
    if not d.act(f"rehome {d.windows()[name]['address']} {workspace}"):
        print("  ! rehome failed")


with Desk("move") as d:
    for name, ws in zip("abcdef", (2, 2, 1, 1, 3, 3)):
        d.open(name, ws)
    d.canvas("open DP-1")
    rehome("b", 1)
    check("out of a canvas: tiled there", at("1", False, *"bcd"), d.places())
    rehome("c", 2)
    check("into a canvas: floats there", at("2", True, *"ac") and at("1", False, *"bd"), d.places())
    rehome("f", 1)
    check("between plain workspaces", at("1", False, *"bdf") and at("3", False, "e"), d.places())
    d.canvas("off all")
    check("closing keeps all that", at("2", False, *"ac") and at("1", False, *"bdf"), d.places())

    d.canvas("open all")
    rehome("a", 3)
    rehome("b", 2)
    check("between canvases", at("3", True, *"ae") and at("2", True, *"bc"), d.places())
    d.canvas("off all")
    check("and after closing", at("3", False, *"ae") and at("2", False, *"bc") and at("1", False, *"df"), d.places())

    d.canvas("open DP-1")
    d.do(f"hl.dsp.window.move({{ workspace = '2', follow = false, {d.target('d')} }})")
    time.sleep(.6)
    check("a window moved in by something else joins the canvas", at("2", True, *"bcd"), d.places())
    d.canvas("off all")
    check("and is tiled after closing", at("2", False, *"bcd"), d.places())
    check("still running", d.alive())
finish()
