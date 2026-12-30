"""Random opening, closing and focusing while canvases come and go. After each
round every window has to be visible where Hyprland says it is.

usage: random_use.py [SEED] [ROUNDS]"""
import random

from desk import *

SEED, ROUNDS = int((sys.argv + ["1"])[1]), int((sys.argv + ["", "25"])[2] if len(sys.argv) > 2 else 25)
PALETTE = [RED, GREEN, BLUE, (255, 255, 0), (255, 0, 255), (0, 255, 255), (255, 128, 0), (128, 0, 255),
           (0, 128, 255), (128, 255, 0), (255, 0, 128), (0, 255, 128)]
random.seed(SEED)
colors, history = {}, []


def new(workspace):
    name = f"w{new.count}"
    colors[name] = PALETTE[new.count % len(PALETTE)]
    new.count += 1
    d.open(name, workspace, f"kitty --class {name} -o background=#{'%02x%02x%02x' % colors[name]} "
                            "-o cursor_shape=beam -o confirm_os_window_close=0 cat")


new.count = 0


def hidden():
    """Windows whose middle doesn't have their color."""
    time.sleep(.4)
    windows, wrong = d.windows(), []
    for number, screen in enumerate(SCREENS, 1):
        here = {n: c for n, c in windows.items() if c["workspace"]["name"] == str(number)}
        if not here:
            continue
        m, (w, h, data) = d.monitors[screen], d.pixels(screen)
        for name, c in here.items():
            x, y = middle(c)
            x, y = x - m["x"], y - m["y"]
            i = (y * w + x) * 3
            if not (0 <= x < w and 0 <= y < h and close_to(data[i:i + 3], colors[name])):
                wrong.append((name, screen, c["at"], c["size"]))
    return wrong


def step(what, action):
    pause = random.choice([.02, .1, .3, .8])
    history.append(f"{what} +{pause}")
    action(pause)


with Desk(f"random-{SEED}") as d:
    for workspace in (1, 2, 2, 2, 3, 4, 4):
        new(workspace)
    bad = 0
    for number in range(ROUNDS):
        history.clear()
        for _ in range(random.randint(1, 3)):
            action = random.choice(["open all", "open DP-1", "toggle", "toggle all", "open DP-2", "off DP-1", "toggle DP-1"])
            step(action, lambda pause: d.canvas(action, pause))
            for _ in range(random.randint(0, 2)):
                names, dice = list(d.windows()), random.random()
                name = random.choice(names)
                if dice < .5 and len(names) > 3:
                    step(f"close {name}", lambda pause: (d.close(name), time.sleep(pause)))
                elif dice < .7:
                    step(f"focus {name}", lambda pause: (d.focus(name), time.sleep(pause)))
                elif len(names) < 9:
                    workspace = random.choice([1, 2, 2, 3, 4])
                    step(f"new on {workspace}", lambda _: new(workspace))
        d.canvas("off all", 1.3)
        wrong = hidden()
        if wrong or d.opened() or not d.alive():
            bad += 1
            check(f"round {number}", False, (history, wrong, d.opened()))
            if not d.alive():
                break
            for name, *_ in wrong:
                d.close(name)
        while len(d.windows()) < 5:
            new(random.choice([1, 2, 3, 4]))
    check(f"{ROUNDS} rounds with seed {SEED}", not bad)
    check("still running", d.alive())
finish()
