"""A game that captures the mouse to look around gets every movement, wherever
the canvas draws it, and the pointer stays on it until something else is used."""
from desk import *


class Game:
    def __init__(self, d, name, *args):
        self.log, self.commands = f"{d.dir}/{name}.log", f"{d.dir}/{name}.in"
        os.mkfifo(self.commands)
        d.do(f"hl.dsp.exec_cmd([[sh -c 'exec {TOOLS}/x11-capture {name} {' '.join(args)} <> {self.commands} > {self.log}']], {{ workspace = '2 silent' }})")
        wait(lambda: name in d.windows(), 15)
        time.sleep(.8)

    def ask(self, command):
        with open(self.commands, "w") as f:
            f.write(command + "\n")
        time.sleep(.4)

    def lines(self):
        with open(self.log) as f:
            return f.read().split("\n")

    def moved(self):
        return next((int(line.split()[1]) for line in reversed(self.lines()) if line.startswith("moved")), 0)


with Desk("capture") as d:
    # One mouse for the whole test: when a mouse goes away, captures end.
    mouse = subprocess.Popen([f"{TOOLS}/vpointer", "1280", "720", "-"], env=d.env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def use_mouse(*commands):
        mouse.stdin.write(" ".join(map(str, commands)) + "\n")
        mouse.stdin.flush()
        assert mouse.stdout.readline() == "done\n"
    d.input = use_mouse
    m = d.monitors["DP-1"]

    def pointer():
        return tuple(int(v) for v in d.ctl("cursorpos").split(","))

    def onto(name):
        d.cursor(d.shown_at(name, "DP-1"))
        d.input("rel", 2, 2, "sleep", 80, "down", "sleep", 60, "up", "sleep", 200)

    def sweep(game, steps=100):
        """Moves the mouse 1500 to the right: what the game got, and how far the pointer went."""
        got, start = game.moved(), pointer()
        d.input(*["rel", 15, 0, "sleep", 10] * steps, "sleep", 300)
        return game.moved() - got, max(abs(a - b) for a, b in zip(start, pointer()))

    d.open("other", 2)
    game = Game(d, "game")
    d.canvas("open DP-1")
    d.move_to("other", m["x"] + 1400, m["y"] + 300)
    for where, (x, y) in {"near": (300, 300), "far from its real place": (3300, 1900)}.items():
        d.move_to("game", m["x"] + x, m["y"] + y)
        d.move_to("other", m["x"] + x + 700, m["y"] + y)
        d.focus("game")
        d.act("fit", 1)
        d.focus("game")
        time.sleep(.6)
        onto("game")
        game.ask("capture")
        got, away = sweep(game)
        check(f"[{where}] the game gets every movement", abs(got - 1500) < 30, got)
        check(f"[{where}] the pointer stays on it", away < 3 and d.focused() == "game", (away, pointer(), d.focused()))
        view, clicks = d.camera("DP-1"), game.lines().count("press 1")
        d.input("mods", CTRL, "sleep", 50, "wheel", 1, "sleep", 50, "down", "sleep", 50, *["rel", 9, 5, "sleep", 10] * 10, "up", "sleep", 50, "mods", 0)
        time.sleep(.4)
        check(f"[{where}] CTRL with clicks and the wheel is the game's too", game.lines().count("press 1") == clicks + 1 and d.camera("DP-1") == view, game.lines()[-5:])

        d.act("search", .8)
        got, away = sweep(game, 25)
        check(f"[{where}] while searching the mouse is free", away > 100, (got, away))
        d.input("key", "Escape", "sleep", 200)
        d.input("key", "Escape", "sleep", 400)
        d.focus("game")
        onto("game")
        got, away = sweep(game)
        check(f"[{where}] and after it the game has it again", abs(got - 1500) < 30 and away < 3, (got, away))

        spot = d.places()["game"][1]
        x, y = pointer()
        d.drag((x, y), (x - 90, y - 60))
        check(f"[{where}] SUPER + drag moves the game", d.places()["game"][1] != spot, d.places())
        onto("game")
        got, away = sweep(game)
        check(f"[{where}] and it still has the mouse", abs(got - 1500) < 30 and away < 3, (got, away))

        d.focus("other")
        time.sleep(.5)
        got, away = sweep(game, 25)
        check(f"[{where}] focusing another window frees the mouse", away > 100, (got, away))
        d.focus("game")
        onto("game")
        got, away = sweep(game)
        check(f"[{where}] going back captures it again", abs(got - 1500) < 30 and away < 3, (got, away))
        game.ask("free")
        got, away = sweep(game, 25)
        check(f"[{where}] the game lets it go", got == 0 and away > 100, (got, away))
    d.close("game")

    # ---- captured the moment it opens
    d.do(f"hl.dsp.exec_cmd([[sh -c 'exec {TOOLS}/x11-menu x11-other > /dev/null']], {{ workspace = '2 silent' }})")
    wait(lambda: any(c["title"] == "x11-other" for c in d.query("clients")), 15)
    x11 = next(c for c in d.query("clients") if c["title"] == "x11-other")
    d.do(f"hl.dsp.window.move({{ x = {m['x'] + 300}, y = {m['y'] + 1000}, window = 'address:{x11['address']}' }})")
    d.move_to("other", m["x"] + 1400, m["y"] + 1000)
    for number, over in enumerate(("empty canvas", "a Wayland app", "an X11 app", "the game")):
        d.act("fit", 1)
        view, zoom = d.camera("DP-1")["view"], d.camera("DP-1")["zoom"]
        if over == "an X11 app":
            at = [int(m[k] + (x11_at + 60 - v) * zoom) for k, x11_at, v in zip("xy", next(c for c in d.query("clients") if c["title"] == "x11-other")["at"], view)]
        elif over == "a Wayland app":
            at = d.shown_at("other", "DP-1")
        else:
            at = (m["x"] + m["width"] // 2, m["y"] + (m["height"] // 2 if over == "the game" else m["height"] - 40))
        d.cursor(at)
        d.input("rel", 2, 2, "sleep", 300)
        game = Game(d, f"early{number}", "now")
        if over != "the game":
            onto(f"early{number}")
        got, away = sweep(game)
        check(f"captured right away with the pointer over {over}", abs(got - 1500) < 30 and away < 3, (got, away, d.focused(), game.lines()[:4]))
        d.close(f"early{number}")
    d.canvas("off all")
    check("still running", d.alive())
    mouse.stdin.close()
finish()
