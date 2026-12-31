"""The place of a slow app stays free until it is there: nothing else moves.
And nothing goes wrong when it never comes, crashes, or the user carries on."""
from desk import *

STATE = f"{ROOT}/.build/test/hold-session"
LOG = f"{STATE}/log"


def saved(late, crash="crash"):
    """A session with workspaces 1 to 3: kitty windows beside a slow app."""
    def window(name, ws, at, size, command):
        return {"address": None, "id": None, "process": hash(name) % 10**6, "class": name, "title": name, "workspace": str(ws),
                "at": at, "size": size, "floating": False, "pinned": False, "fullscreen": 0, "run": None, "command": command}

    def kitty(name, *place):
        return window(name, *place, ["kitty", "--class", name, "-o", "confirm_os_window_close=0", "cat"])

    def app(name, seconds, *place):
        return window(name, *place, ["python3", f"{APPS}/late.py", name, str(seconds)])
    return {"instance": "another", "saved": "", "windows": [
        kitty("a1", 1, [0, 0], [500, 1000]), app("late1", late, 1, [500, 0], [1500, 600]), kitty("b1", 1, [500, 600], [1500, 400]),
        app("late2", late, 2, [0, 0], [1200, 1000]), kitty("a2", 2, [1200, 0], [800, 500]), kitty("b2", 2, [1200, 500], [800, 500]),
        kitty("a3", 3, [0, 0], [1000, 1000]), app("bad", crash, 3, [1000, 0], [1000, 1000])]}


def begin(d, late, wait=60, **more):
    shutil.rmtree(STATE, ignore_errors=True)
    os.makedirs(STATE)
    with open(f"{STATE}/session.json", "w") as f:
        json.dump(saved(late, **more), f)
    return d.restore("start", STATE, wait=wait)


def watch(d, seconds, until=lambda seen: False):
    """Every place each window has been seen at, first the first."""
    seen, end = {}, time.time() + seconds
    while time.time() < end and not until(seen):
        for name, place in d.places().items():
            if not place[0].startswith("special") and place not in seen.setdefault(name, []):
                seen[name].append(place)
        time.sleep(.02)
    return seen


def empty_share(d, screen, x, y, w, h):
    """How much of a part of the screen (in percent of it) shows only wallpaper."""
    width, height, data = d.pixels(screen)
    corner = data[(5 * width + 5) * 3:(5 * width + 5) * 3 + 3]
    spots = [(px, py) for px in range(int(x * width), int((x + w) * width), 9) for py in range(int(y * height), int((y + h) * height), 9)]
    return round(100 * sum(close_to(data[(py * width + px) * 3:(py * width + px) * 3 + 3], corner, 12) for px, py in spots) / len(spots))


KITTIES = {"a1", "b1", "a2", "b2", "a3"}

with Desk("hold") as d:
    os.environ["PYTHONUNBUFFERED"] = "1"
    program = begin(d, 9)
    seen = watch(d, 25, lambda seen: {"late1", "late2"} <= seen.keys() and not time.sleep(1))
    check("every window opened", KITTIES | {"late1", "late2"} <= seen.keys(), list(seen))
    moved = {name: places for name, places in seen.items() if len(places) > 1}
    check("no window was ever seen anywhere but in its place", not moved, moved)
    where = d.places()
    check("the slow app got its size", where["late1"][2][0] > 1300 and 550 < where["late1"][2][1] < 700, where["late1"])
    d.close("bad") if "bad" in d.windows() else None
    check("a crashed app's place is given up later, not at once", d.spots() == ["3"], d.spots())
    # The user goes on right after login: a closed window leaves no gap behind.
    # Up to 10 seconds it may still be a startup window, whose place is kept.
    time.sleep(11)
    d.close("late1")
    check("a window the user closes soon after leaves its gap for a few seconds only", wait(lambda: "1" not in d.spots(), 9), d.spots())
    time.sleep(.3)
    check("and its neighbour takes the room", d.windows()["b1"]["size"][1] > 1000, d.places())
    d.focus("a2")
    d.do('hl.dsp.window.swap({ direction = "l" })')
    time.sleep(1)
    d.close("late2")
    check("where the user has moved windows, it leaves none", wait(lambda: "2" not in d.spots(), 1.5), d.spots())
    os.killpg(program.pid, signal.SIGKILL)
    time.sleep(1)
    check("without the program its places close by themselves", not d.spots() and d.windows()["a3"]["size"][0] > 1800, d.places())
    check("and every window is still there", KITTIES <= d.windows().keys(), list(d.windows()))
    check("still running", d.alive())

with Desk("hold-user") as d:
    program = begin(d, "never", wait=14)
    wait(lambda: KITTIES <= d.windows().keys() and len(d.spots()) == 3, 12)
    time.sleep(1)
    check("places are kept", sorted(d.spots()) == ["1", "2", "3"], d.spots())
    check("and look empty", empty_share(d, "DP-2", .3, .1, .6, .4) == 100, empty_share(d, "DP-2", .3, .1, .6, .4))
    d.do("hl.dsp.cursor.move({ x = 1920 + 1200, y = 300 })")
    d.focus("a1")
    d.do('hl.dsp.focus({ direction = "r" })')
    time.sleep(.3)
    check("arrows skip an empty place", d.focused() in ("a1", "b1"), d.query("activewindow"))
    d.open("mine", 2)
    d.close("b2")
    d.canvas("open all")
    check("the canvas opens meanwhile", {"DP-2", "DP-1", "HDMI-A-2"} <= set(d.opened()), d.opened())
    shown = d.act("search") and d.state()["selected"]
    check("search does not find empty places", not str(shown).startswith("spot"), shown)
    d.input("key", "Escape", "sleep", 200, "key", "Escape")
    d.canvas("off all")
    check("the places are still kept after it", sorted(d.spots()) == ["1", "2", "3"], (d.spots(), d.places()))
    check("the user's own window stays", d.places()["mine"][0] == "2" and "b2" not in d.windows(), d.places())
    check("places close after the time limit", wait(lambda: not d.spots(), 14) is not None or not d.spots(), d.spots())
    time.sleep(.5)
    size = d.windows()["a3"]["size"]
    check("the others take the room", size[0] > 1800 and size[1] > 1000, d.places())
    check("still running", d.alive())
    os.killpg(program.pid, signal.SIGKILL)

with Desk("hold-crash") as d:
    program = begin(d, 9)
    # Once it started the apps, but before they are in their places.
    wait(lambda: len(d.spots()) == 3 and KITTIES <= d.windows().keys(), 10)
    os.killpg(program.pid, signal.SIGKILL)
    wait(lambda: {"late1", "late2"} <= d.windows().keys(), 20)
    time.sleep(1)
    hidden = [name for name, place in d.places().items() if place[0].startswith("special")]
    check("if the program crashes, every window can still be seen", KITTIES | {"late1", "late2"} <= d.windows().keys() and not hidden, d.places())
    check("still running", d.alive())

with Desk("hold-later") as d:
    program = begin(d, 12, wait=5)
    wait(lambda: KITTIES <= d.windows().keys(), 8)
    wait(lambda: not d.spots(), 10)
    check("the room is used until then", d.windows()["a3"]["size"][0] > 1800, d.places())
    wait(lambda: {"late1", "late2"} <= d.windows().keys(), 20)
    time.sleep(3)
    where = d.places()
    check("an app that comes after the limit still gets its place", where["late1"][2][0] > 1300 and 550 < where["late1"][2][1] < 700 and where["late2"][2][0] > 1000, where)
    check("still running", d.alive())
    os.killpg(program.pid, signal.SIGKILL)
with open(LOG) as f:
    print(f.read())
finish()
