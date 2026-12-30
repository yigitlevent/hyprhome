"""What a canvas remembers: where you look, and the place and size of windows.
Everything on it is on the grid."""
from desk import *

GRID = 30


def named(title):
    return next((c for c in d.clients() if c["title"] == title), None)


def show(title, name="app", workspace=2, size=None):
    """Open a window of an app, with a title of its own."""
    size = f"-o remember_window_size=no -o initial_window_width={size[0]} -o initial_window_height={size[1]} " if size else ""
    d.do(f"hl.dsp.exec_cmd([[kitty --class {name} --title '{title}' {size}-o confirm_os_window_close=0 cat]], {{ workspace = '{workspace} silent' }})")
    wait(lambda: named(title), 8)
    time.sleep(.9)
    return named(title)


def shut(title):
    d.do(f"hl.dsp.window.close({{ window = 'address:{named(title)['address']}' }})")
    wait(lambda: not named(title), 5)
    time.sleep(.3)


def on_grid(c):
    return all(v % GRID == 0 for v in c["at"] + c["size"])


def view(screen="DP-1"):
    c = d.camera(screen)
    return [c["zoom"], *c["view"]]


def alike(a, b, by=3):
    return all(abs(x - y) <= by for x, y in zip(a, b)) and abs(a[0] - b[0]) < .01


def spot(title, screen="DP-1", fx=.5, fy=.5):
    m, (x, y, w, h), c = d.monitors[screen], d.camera(screen)["view"], named(title)
    return (int(m["x"] + (c["at"][0] + c["size"][0] * fx - x) / w * m["width"]),
            int(m["y"] + (c["at"][1] + c["size"][1] * fy - y) / h * m["height"]))


def in_view(title, screen="DP-1"):
    m, (x, y) = d.monitors[screen], spot(title, screen)
    return m["x"] <= x < m["x"] + m["width"] and m["y"] <= y < m["y"] + m["height"]


def use(title):
    d.do(f"hl.dsp.focus({{ window = 'address:{named(title)['address']}' }})")
    time.sleep(.6)


def resize(title, dx, dy):
    """With SUPER and the right mouse button, from the bottom right."""
    use(title)
    d.cursor(spot(title, fx=.8, fy=.8))
    d.input("mods", SUPER, "sleep", 60, "rdown", "sleep", 80, *["rel", dx / 10, dy / 10, "sleep", 12] * 10,
            "sleep", 100, "rup", "sleep", 60, "mods", 0)
    time.sleep(.5)


with Desk("memory") as d:
    # ---- the view
    d.do("hl.dsp.focus({ monitor = 'DP-1' })")
    d.canvas("open DP-1")
    first = view()
    for action in ("zoom out", "zoom out", "pan right", "pan down"):
        d.act(action)
    looked = view()
    d.canvas("off all")
    d.canvas("open DP-1")
    check("a canvas opens with the view it had", not alike(looked, first) and alike(view(), looked), (looked, view()))
    before = looked
    d.act("zoom in")
    d.act("pan left")
    looked = view()
    time.sleep(1.2)
    d.relogin()
    d.do("hl.dsp.focus({ monitor = 'DP-1' })")
    d.canvas("open DP-1")
    check("also after a new login, when it was left open", not alike(looked, before) and alike(view(), looked), (looked, view()))
    d.canvas("open DP-2")
    check("each screen has its own", abs(view("DP-2")[0] - .72) < .01, view("DP-2"))

    # ---- the size
    a = show("a", size=(707, 433))
    check("a new window is on the grid", on_grid(a), a["at"] + a["size"])
    resize("a", 160, 110)
    a2 = named("a")
    check("a resized one too", on_grid(a2) and a2["size"] != a["size"], a2["at"] + a2["size"])
    b = show("b", size=(500, 300))
    check("the next window of the app is as big", b["size"] == a2["size"] and on_grid(b), (a2["size"], b["size"]))
    check("beside the first, in view", b["at"] != a2["at"] and in_view("b"), (a2["at"], b["at"], view()))
    other = show("other", "another", size=(450, 330))
    check("another app has its own size", other["size"] == [450, 330], other["size"])
    shut("other")
    d.canvas("off DP-2")
    show("t", workspace=1)
    wide = named("t")
    d.drag(middle(wide), (d.monitors["DP-2"]["x"] + 1800, 500), (d.monitors["DP-1"]["x"] + 900, 600))
    t = named("t")
    check("a window dragged in gets it as well", not wide["floating"] and t["floating"] and t["size"] == a2["size"] and on_grid(t), t["at"] + t["size"])
    show("m", workspace=1)
    d.do(f"hl.dsp.window.move({{ workspace = '2', follow = false, window = 'address:{named('m')['address']}' }})")
    time.sleep(.8)
    m = named("m")
    check("and one a script moves in", m["size"] == a2["size"] and on_grid(m), m["at"] + m["size"])
    resize("b", -120, -60)
    b = named("b")
    check("resizing one leaves the others alone", named("a")["size"] == a2["size"] != b["size"], (named("a")["size"], b["size"]))

    # ---- the place
    for title in ("b", "t", "m"):
        shut(title)
    a = named("a")
    shut("a")
    for _ in range(6):
        d.act("pan right")
    check("(looking elsewhere)", view()[1] > a["at"][0] + a["size"][0], view())
    again = show("another title")
    check("opened again, it is back in its place", again["at"] in (a["at"], b["at"], t["at"], m["at"]) and on_grid(again), (again["at"], a["at"]))
    check("and it was the last one closed", again["at"] == a["at"], (again["at"], a["at"]))
    check("as big as the app was last", again["size"] == b["size"], (again["size"], b["size"]))
    check("and you look at it", in_view("another title"), view())

    # ---- the grid
    d.do(f"hl.dsp.window.move({{ x = {again['at'][0] + 47}, y = {again['at'][1] + 13}, window = 'address:{again['address']}' }})")
    show("n", "new")
    check("a window moved by a script settles on the grid", on_grid(named("another title")), named("another title")["at"])
    d.do(f"hl.dsp.focus({{ window = 'address:{again['address']}' }})")
    d.canvas("open DP-2")
    use("another title")
    size = named("another title")["size"]
    d.act("send left")
    c = named("another title")
    check("sent to the canvas on the left: in view, as big, on the grid",
          c["workspace"]["name"] == "1" and in_view("another title", "DP-2") and c["size"] == size and on_grid(c), (c["workspace"], c["at"], c["size"], view("DP-2")))
    check("with the focus", d.query("activewindow").get("title") == "another title", d.query("activewindow").get("title"))
    d.canvas("off all")
    c = named("another title")
    check("it stays on that screen when the canvas closes", c["workspace"]["name"] == "1" and not c["floating"], (c["workspace"], c["floating"]))
    d.canvas("open DP-1")
    d.do(f"hl.dsp.focus({{ window = 'address:{named('n')['address']}' }})")
    d.act("send left")
    c = named("n")
    check("sent to a screen without a canvas: tiled", c["workspace"]["name"] == "1" and not c["floating"], (c["workspace"], c["floating"]))
    d.act("send right")
    c = named("n")
    check("and back onto the canvas", c["workspace"]["name"] == "2" and c["floating"] and on_grid(c) and in_view("n"), (c["workspace"], c["at"], view()))

    # ---- what doesn't count
    d.do(f"hl.dsp.exec_cmd([[python3 {APPS}/dialog.py talker]], {{ workspace = '2 silent' }})")
    wait(lambda: named("dialog"), 10)
    time.sleep(1)
    main, dialog = named("main"), named("dialog")
    check("a dialog keeps its size, rounded up to the grid", on_grid(dialog) and dialog["size"][0] < 420 and dialog["size"] != main["size"], (main["size"], dialog["size"]))
    shut("dialog")
    time.sleep(1)
    shut("main")
    show("starting", "slow", size=(300, 240))
    shut("starting")
    late = show("started", "slow", size=(840, 600))
    check("a startup window doesn't decide how big the app is", late["size"][0] > 700, late["size"])
    check("still running", d.alive())
finish()
