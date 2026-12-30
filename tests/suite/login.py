"""The login restore as the plugin starts it: on only when asked, once, and with
floating, maximized and pinned windows."""
from desk import *


def window(name, ws, at, size, **more):
    return dict({"address": None, "id": None, "process": hash(name) % 10**6, "class": name, "title": name, "workspace": str(ws), "at": at, "size": size,
                 "floating": False, "pinned": False, "fullscreen": 0, "run": None,
                 "command": ["kitty", "--class", name, "-o", "confirm_os_window_close=0", "cat"]}, **more)


SESSION = {"instance": "another", "saved": "", "windows": [
    window("left", 2, [0, 0], [700, 1000]), window("right", 2, [700, 0], [1300, 1000]),
    window("float", 2, [1920 * 2 + 300, 200], [640, 480], floating=True),
    window("max", 3, [0, 0], [1000, 1000], fullscreen=1), window("under", 3, [1000, 0], [1000, 1000]),
    window("named", "name:work", [0, 0], [1000, 1000]), window("alone", 1, [0, 0], [1000, 1000])]}
FILES = {"state/hyprhome/session.json": json.dumps(SESSION)}
LUA = 'hl.plugin.spatialoverview.restore({{ enabled = {}, program = "{}", skip = {{ "secret" }}, wait = 30 }})'

with Desk("login-off", LUA.format("false", RESTORE), FILES) as d:
    time.sleep(5)
    check("nothing is restored unless it is turned on", not d.windows(), d.places())

with Desk("login", LUA.format("true", RESTORE), FILES) as d:
    def log():
        with open(f"{d.dir}/state/hyprhome/log") as f:
            return f.read()

    names = {w["class"] for w in SESSION["windows"]}
    wait(lambda: names <= d.windows().keys(), 15)
    check("the plugin starts it, and every window opens", names <= d.windows().keys(), list(d.windows()))
    d.ctl("reload")
    wait(lambda: "restored" in log(), 30)
    time.sleep(2)
    now, w = d.places(), d.windows()
    check("a config reload does not restore twice", len(d.clients()) == len(names) and log().count("restoring") == 1, (len(d.clients()), log()))
    check("tiled windows", now["left"][0] == now["right"][0] == "2" and now["left"][1][0] < now["right"][1][0] and 1.7 < now["right"][2][0] / now["left"][2][0] < 2, now)
    check("a floating window", now["float"] == ("2", (4140, 200), (640, 480), True), now["float"])
    check("a maximized window", w["max"]["fullscreen"] == 1 and now["max"][0] == "3", w["max"]["fullscreen"])
    check("a named workspace", now["named"][0] == "work", now["named"])
    d.open("secret", 1)
    d.open("fresh", 1)

    def saved():
        with open(f"{d.dir}/state/hyprhome/session.json") as f:
            return {e["class"] for e in json.load(f)["windows"]}
    wait(lambda: "fresh" in saved(), 45)
    check("it keeps saving, without the skipped ones", saved() == names | {"fresh"}, saved())
    check("no error on the screen", d.ctl("configerrors") in ("", "no errors"), d.ctl("configerrors"))
    check("still running", d.alive())
    print(log())


def running():
    """Restore programs of this desktop; other tests have theirs."""
    found = subprocess.run(["pgrep", "-fx", f"{RESTORE} start"], capture_output=True, text=True).stdout.split()
    return [pid for pid in found if f"{d.dir}/state" in read(f"/proc/{pid}/environ")]


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


wait(lambda: not running(), 20)
check("the program ends with Hyprland", not running(), running())
finish()
