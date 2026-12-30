"""X11 apps: clicks land where the window is drawn, and menus the app places
itself open next to it."""
import re

from desk import *

BROWN, MAGENTA = (0x5a, 0x2a, 0x08), (255, 0, 255)

with Desk("x11") as d:
    log = f"{d.dir}/x11.log"

    def lines():
        with open(log) as f:
            return f.read()
    d.open("a", 2)
    known = set(d.windows())
    d.do(f"hl.dsp.exec_cmd([[sh -c '{TOOLS}/x11-menu x11-test > {log}']], {{ workspace = '2 silent' }})")
    wait(lambda: any(c["title"] == "x11-test" for c in d.query("clients")), 15)
    time.sleep(.5)
    window = next(c for c in d.query("clients") if c["title"] == "x11-test")
    check("it is an X11 window", window["xwayland"], window)
    m = d.monitors["DP-1"]

    for where in ("where it was", "moved"):
        d.canvas("open DP-1")
        if where == "moved":
            d.do(f"hl.dsp.window.move({{ x = {m['x'] + 300}, y = {m['y'] + 640}, window = 'address:{window['address']}' }})")
            time.sleep(.6)
        box = d.box_of("DP-1", BROWN)
        check(f"[{where}] it is drawn", box)
        if box:
            d.cursor((m["x"] + (box[0] + box[2]) // 2, m["y"] + (box[1] + box[3]) // 2))
            clicks = lines().count("press 1")
            d.input("rel", 1, 1, "sleep", 100, "down", "sleep", 60, "up", "sleep", 200)
            check(f"[{where}] a click reaches it", lines().count("press 1") > clicks, lines())
            at = re.findall(r"press 1 at (-?\d+),(-?\d+)", lines())[-1:]
            c = next(c for c in d.query("clients") if c["title"] == "x11-test")
            check(f"[{where}] in the middle, where the pointer is",
                  at and all(abs(int(v) - s / 2) < 12 for v, s in zip(at[0], c["size"])), (at, c["size"]))
            d.input("rdown", "sleep", 60, "rup", "sleep", 500)
            menu = d.box_of("DP-1", MAGENTA)
            zoom = d.camera("DP-1")["zoom"]
            check(f"[{where}] its menu opens", menu)
            check(f"[{where}] beside the pointer",
                  menu and all(abs(menu[i] - box[i] - o * zoom) < 14 for i, o in ((0, 40), (1, 60))), (box, menu, zoom))
            if menu:
                d.cursor((m["x"] + menu[0] + 100, m["y"] + menu[1] + 50))
                d.input("rel", 1, 1, "sleep", 100, "down", "sleep", 60, "up", "sleep", 200)
                at = re.findall(r"menu press at (-?\d+),(-?\d+)", lines())[-1:]
                check(f"[{where}] and a click lands on the right spot in it", at and abs(int(at[0][0]) - 101) < 6 and abs(int(at[0][1]) - 51) < 6, at)
            d.cursor((m["x"] + box[0] + 20, m["y"] + box[1] + 20))
            d.input("rel", 1, 1, "sleep", 60, "down", "sleep", 60, "up", "sleep", 200)
        d.canvas("off all")
    check("it is tiled after closing", not any(c["floating"] for c in d.query("clients") if c["title"] == "x11-test"))
    check("still running", d.alive())
finish()
