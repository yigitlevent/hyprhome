"""Over a window its app picks the cursor or hides it; elsewhere on a canvas it is
the canvas's own."""
from desk import *

CYAN = (0, 255, 255)

with Desk("cursor", "hl.config({ cursor = { no_hardware_cursors = 1 } })") as d:
    # One mouse for the whole test: when a mouse goes away, captures end.
    mouse = subprocess.Popen([f"{TOOLS}/vpointer", "1280", "720", "-"], env=d.env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def use_mouse(*commands):
        mouse.stdin.write(" ".join(map(str, commands)) + "\n")
        mouse.stdin.flush()
        assert mouse.stdout.readline() == "done\n"
    d.input = use_mouse
    m = d.monitors["DP-1"]
    log, commands = f"{d.dir}/app.log", f"{d.dir}/app.in"
    os.mkfifo(commands)
    d.do(f"hl.dsp.exec_cmd([[sh -c 'exec {TOOLS}/x11-capture app <> {commands} > {log}']], {{ workspace = '2 silent' }})")
    assert wait(lambda: "app" in d.windows(), 15)
    time.sleep(1)

    def ask(command):
        with open(commands, "w") as f:
            f.write(command + "\n")
        time.sleep(.4)

    def drawn():
        """Whose cursor is on the screen: the app's (a cyan square), another one or none."""
        def shot(*args):
            subprocess.run(["grim", *args, "-t", "ppm", "-o", "DP-1", f"{d.dir}/cursor.ppm"], env=d.env, check=True)
            with open(f"{d.dir}/cursor.ppm", "rb") as f:
                return f.read()[-m["width"] * m["height"] * 3:]
        time.sleep(.4)
        x, y = (int(v) for v in d.ctl("cursorpos").split(","))
        x, y = x - m["x"], y - m["y"]
        with_it = shot("-c")
        around = [with_it[(row * m["width"] + column) * 3:][:3] for row in range(max(0, y - 12), min(m["height"], y + 24))
                  for column in range(max(0, x - 12), min(m["width"], x + 24))]
        if sum(close_to(p, CYAN, 40) for p in around) > 300:
            return "app"
        # The others are black with a white edge
        return "other" if any(min(p) > 180 for p in around) else "none"

    def onto_app():
        d.cursor(d.shown_at("app", "DP-1"))
        d.input("rel", 2, 2, "sleep", 150)

    def onto_empty():
        d.cursor((m["x"] + 40, m["y"] + m["height"] - 60))
        d.input("rel", 2, 2, "sleep", 150)

    d.canvas("open DP-1")
    d.act("fit", 1)
    onto_app()
    check("over a window it is the app's", drawn() == "app", drawn())
    d.input("down", "sleep", 60, "up", "sleep", 200)
    ask("capture")
    d.input(*["rel", 5, 0, "sleep", 10] * 20)
    check("hidden while the app has captured the mouse", drawn() == "none", drawn())
    ask("free")
    d.input("rel", 2, 0, "sleep", 100)
    check("back when the app lets it go", drawn() == "app", drawn())
    onto_empty()
    check("an arrow over empty canvas", drawn() == "other", drawn())
    d.input("mods", CTRL, "sleep", 60, "wheel", -1, "sleep", 300, "wheel", 1, "sleep", 300, "mods", 0)
    check("still an arrow after zooming there", drawn() == "other", drawn())
    ask("capture")
    onto_app()
    check("hidden when it comes onto an app that has captured it", drawn() == "none", drawn())
    ask("free")
    d.act("search")
    d.act("search app")
    d.input("key", "Escape", "sleep", 200, "key", "Escape", "sleep", 600)
    onto_app()
    check("the app's again after searching", drawn() == "app", drawn())
    d.drag(d.shown_at("app", "DP-1"), (m["x"] + 700, m["y"] + 500))
    d.input("rel", 2, 0, "sleep", 150)
    check("the app's again after dragging it", drawn() == "app", drawn())
    onto_empty()
    d.canvas("off all")
    onto = middle(d.windows()["app"])
    d.cursor(onto)
    d.input("rel", 2, 2, "sleep", 150)
    check("the app's without a canvas", drawn() == "app", drawn())
    check("still running", d.alive())
    mouse.stdin.close()
finish()
