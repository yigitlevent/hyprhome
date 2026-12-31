"""An app shown inside another X11 app's window (the game in Godot's editor)
stays in its place there, whatever the camera and the outer window do."""
from desk import *

PLACE, SIZE = (300, 200), [600, 400]

with Desk("embedded") as d:
    m = d.monitors["DP-1"]
    log = f"{d.dir}/embed.log"

    def inside(what, ws="2"):
        """The inner window is in its place, in size, and drawn there."""
        at = d.windows()
        outer, inner = at.get("outer"), at.get("outer-inner")
        if not outer or not inner:
            return check(what, False, sorted(at))
        off = [inner["at"][i] - outer["at"][i] - PLACE[i] for i in (0, 1)]
        check(what, max(map(abs, off)) <= 1 and inner["size"] == SIZE and inner["workspace"]["name"] == ws,
              (off, inner["size"], inner["workspace"]["name"], outer["at"]))

    def drawn(what):
        (left, top), (right, bottom) = (d.shown_at("outer", "DP-1", (PLACE[0] + x) / 1200, (PLACE[1] + y) / 800) for x, y in ((0, 0), SIZE))
        seen, want = d.box_of("DP-1", RED), (left - m["x"], top - m["y"], right - m["x"], bottom - m["y"])
        check(what, seen and all(abs(a - b) <= 8 for a, b in zip(seen, want)), (seen, want))

    def told():
        with open(log) as f:
            return f.read().split("\n")[:-1]

    d.open("other", 2)
    d.canvas("open DP-1")
    d.do(f"hl.dsp.exec_cmd([[sh -c 'exec {TOOLS}/x11-embed outer {PLACE[0]} {PLACE[1]} {SIZE[0]} {SIZE[1]} > {log}']], {{ workspace = '2 silent' }})")
    wait(lambda: "outer-inner" in d.windows(), 15)
    time.sleep(1)
    for where, (x, y) in {"near": (400, 200), "far from its real place": (6000, 3000), "left of every screen": (-9000, -4000)}.items():
        d.do(f"hl.dsp.window.resize({{ x = 1200, y = 800, {d.target('outer')} }})")
        d.move_to("outer", m["x"] + x, m["y"] + y)
        d.move_to("other", m["x"] + x + 1300, m["y"] + y)
        d.focus("outer")
        d.act("fit", 1)
        inside(f"[{where}] it is in its place")
        drawn(f"[{where}] and drawn there")
        before = told()
        for action in ("zoom in", "zoom in", "zoom in", "pan right", "pan down", "zoom out", "zoom out", "zoom out", "zoom out", "pan left", "fit"):
            d.act(action, .3)
        d.focus("outer")
        d.act("fit", 1)
        inside(f"[{where}] after zooming and moving the view")
        drawn(f"[{where}] and drawn there")
        check(f"[{where}] the app wasn't told of the camera", told() == before, told()[len(before):])

        spot, (sx, sy) = d.windows()["outer"]["at"], d.shown_at("outer", "DP-1", .5, .9)
        d.drag((sx, sy), (sx - 160, sy - 90))
        check(f"[{where}] SUPER + drag moves the outer window", d.windows()["outer"]["at"] != spot, spot)
        inside(f"[{where}] and the inner one with it")
        spot, (sx, sy) = d.windows()["outer"]["at"], d.shown_at("outer-inner", "DP-1")
        d.drag((sx, sy), (sx + 160, sy + 90))
        check(f"[{where}] dragging the inner one moves both", d.windows()["outer"]["at"] != spot, spot)
        inside(f"[{where}] and it is still in its place")
        d.act("fit", 1)
        drawn(f"[{where}] and drawn there")

    d.focus("outer-inner")
    d.act("arrange", 1)
    inside("tidying up keeps it in its place")
    d.act("undo", 1)
    inside("so does undoing that")
    d.focus("outer")
    d.act("fit", 1)
    drawn("focusing the outer window doesn't cover it")
    d.canvas("off all", 2)
    d.canvas("open DP-1", 2)
    d.act("fit", 1)
    at = d.windows()
    off = [b - a for a, b in zip(at["outer"]["at"], at["outer-inner"]["at"])]
    check("the canvas off and on again", max(abs(a - b) for a, b in zip(off, PLACE)) <= 1, (off, at["outer"]["size"], at["outer-inner"]["size"]))
    d.close("outer-inner")
    check("closing it leaves the outer window", "outer" in d.windows() and "outer-inner" not in d.windows(), sorted(d.windows()))
    check("still running", d.alive())
finish()
