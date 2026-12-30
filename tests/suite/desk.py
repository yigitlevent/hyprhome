"""A hidden Hyprland with four virtual screens, for the tests.

It runs inside a headless KWin, so nothing shows up on your desktop and your
own session and settings are never touched. Files go to .build/test/<name>/.
"""
import json
import os
import shutil
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APPS = f"{HERE}/apps"
TOOLS = f"{ROOT}/.build"
PLUGIN = os.environ.get("TEST_PLUGIN", f"{ROOT}/.build/dev/hyprhome.so")
RESTORE = os.environ.get("TEST_RESTORE", f"{ROOT}/.build/hyprhome-restore")
RUNTIME = os.environ["XDG_RUNTIME_DIR"]

# Workspace 1 is on the first of these, 2 on the second, and so on.
SCREENS = ["DP-2", "DP-1", "HDMI-A-2", "HDMI-A-1"]
SUPER, CTRL, ALT = 64, 4, 8
RED, GREEN, BLUE = (255, 0, 0), (0, 255, 0), (0, 0, 255)

CONFIG = """
hl.monitor({ output = "", mode = "1920x1080@60", position = "auto", scale = 1 })
hl.config({
  general = { gaps_in = 5, gaps_out = 20, border_size = 2, layout = "dwindle" },
  dwindle = { preserve_split = true },
  animations = { enabled = false },
  misc = { disable_hyprland_logo = true },
  ecosystem = { no_update_news = true, no_donation_nag = true },
})
for ws, m in ipairs({ "DP-2", "DP-1", "HDMI-A-2", "HDMI-A-1" }) do
  hl.workspace_rule({ workspace = tostring(ws), monitor = m, default = true, persistent = true })
end
hl.window_rule({ name = "no-maximize", match = { class = ".*" }, suppress_event = "maximize" })
hl.bind("SUPER + mouse:272", hl.dsp.window.drag(), { mouse = true })
"""


class Desk:
    def __init__(self, name, config="", files={}, plugin=True):
        """config is added to the end of hyprland.lua; files ({path: text}) are
        there, in the folder of this desktop, before it starts; plugin=False
        starts it without hyprhome."""
        self.name = name
        self.dir = f"{ROOT}/.build/test/{name}"
        shutil.rmtree(self.dir, ignore_errors=True)
        os.makedirs(self.dir)
        for path, text in files.items():
            os.makedirs(os.path.dirname(f"{self.dir}/{path}"), exist_ok=True)
            with open(f"{self.dir}/{path}", "w") as f:
                f.write(text)
        self.plugin = plugin
        self.hypr = self.kwin = None
        try:
            self._start(config)
        except BaseException:
            self.stop()
            raise

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.stop()

    def _start(self, config):
        base = {k: v for k, v in os.environ.items()
                if k not in ("DISPLAY", "WAYLAND_DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE")}
        # Everything of this desktop, its home folder included, is in self.dir. That
        # goes for KWin too: it saves its screens, and would replace your own there.
        self.config = f"{self.dir}/config/hypr"
        base.update(HOME=f"{self.dir}/home", XDG_CONFIG_HOME=f"{self.dir}/config", XDG_DATA_HOME=f"{self.dir}/data",
                    XDG_STATE_HOME=f"{self.dir}/state", XDG_CACHE_HOME=f"{self.dir}/cache")
        for folder in (base["HOME"], self.config):
            os.makedirs(folder, exist_ok=True)
        sock = f"canvas-test-{self.name}"
        self.kwin = subprocess.Popen(
            ["dbus-run-session", "kwin_wayland", "--virtual", "--no-lockscreen",
             "--no-global-shortcuts", "--width", "1920", "--height", "1080", "--socket", sock],
            env=base, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
        wait(lambda: os.path.exists(f"{RUNTIME}/{sock}"), 15)
        time.sleep(1)

        env = dict(base, WAYLAND_DISPLAY=sock)
        lines = [CONFIG]
        if self.plugin:
            lines += [f'hl.plugin.load("{PLUGIN}")', f'dofile("{ROOT}/examples/hyprhome.lua")']
        with open(f"{self.config}/hyprland.lua", "w") as f:
            f.write("\n".join([*lines, config]) + "\n")
        self.env = env
        self._login()

    def _login(self):
        env = self.env
        with open(f"{self.dir}/hyprland.log", "a") as log:
            self.hypr = subprocess.Popen(["Hyprland", "--config", f"{self.config}/hyprland.lua"],
                                         env=env, stdout=log, stderr=log, start_new_session=True)

        def instance():
            found = json.loads(subprocess.check_output(["hyprctl", "instances", "-j"]))
            return next((i for i in found if i["pid"] == self.hypr.pid), None)
        found = wait(instance, 20)
        assert found, f"Hyprland did not start, see {self.dir}/hyprland.log"
        self.signature = found["instance"]
        self.env = dict(env, WAYLAND_DISPLAY=found["wl_socket"],
                        HYPRLAND_INSTANCE_SIGNATURE=self.signature)
        time.sleep(1.5)
        for screen in SCREENS:
            self.ctl("output", "create", "headless", screen)
        time.sleep(1)
        self.monitors = {m["name"]: m for m in self.query("monitors")}

    def relogin(self):
        """Log out and in again."""
        self.hypr.terminate()
        self.hypr.wait(10)
        self.env.update(WAYLAND_DISPLAY=f"canvas-test-{self.name}")
        self.env.pop("HYPRLAND_INSTANCE_SIGNATURE")
        self._login()

    def stop(self):
        for p in (self.hypr, self.kwin):
            if not p:
                continue
            for how in (signal.SIGTERM, signal.SIGKILL):
                try:
                    os.killpg(p.pid, how)
                    p.wait(5)
                    break
                except (ProcessLookupError, subprocess.TimeoutExpired):
                    pass

    def alive(self):
        return self.hypr.poll() is None

    # ---- Hyprland

    def ctl(self, *args):
        return subprocess.run(["hyprctl", "-i", self.signature, *args], capture_output=True,
                              text=True, timeout=10).stdout.strip()

    def query(self, what):
        return json.loads(self.ctl("-j", what))

    def do(self, dispatcher):
        reply = self.ctl("dispatch", dispatcher)
        if reply != "ok":
            print("  !", dispatcher, "->", reply)
        return reply == "ok"

    def clients(self):
        """Every window, without the invisible ones that keep places free."""
        return [c for c in self.query("clients") if c["class"] != "hyprhome-spot"]

    def spots(self):
        """Workspaces of the places kept free now (filled ones are parked)."""
        return [c["workspace"]["name"] for c in self.query("clients")
                if c["class"] == "hyprhome-spot" and not c["workspace"]["name"].startswith("special")]

    def windows(self):
        return {c["class"]: c for c in self.clients()}

    def target(self, name):
        return f"window = 'address:{self.windows()[name]['address']}'"

    def places(self, only=None):
        """{class: (workspace, position, size, floating)}"""
        return {k: (c["workspace"]["name"], tuple(c["at"]), tuple(c["size"]), c["floating"])
                for k, c in sorted(self.windows().items()) if not only or k in only}

    def open(self, name, workspace, command=None, color=None):
        look = f"-o background=#{'%02x%02x%02x' % color} " if color else ""
        command = command or f"kitty --class {name} {look}-o confirm_os_window_close=0 cat"
        self.do(f"hl.dsp.exec_cmd([[{command}]], {{ workspace = '{workspace} silent' }})")
        wait(lambda: name in self.windows(), 8)
        time.sleep(.3)

    def focus(self, name):
        self.do(f"hl.dsp.focus({{ {self.target(name)} }})")

    def focused(self):
        return self.query("activewindow").get("class")

    def close(self, name):
        self.do(f"hl.dsp.window.close({{ {self.target(name)} }})")
        time.sleep(.4)

    def move_to(self, name, x, y):
        self.do(f"hl.dsp.window.move({{ x = {x}, y = {y}, {self.target(name)} }})")
        time.sleep(.4)

    def split(self, name, side, new, workspace, ratio=None):
        """Open a window beside another one."""
        self.focus(name)
        self.do(f'hl.dsp.layout("preselect {side}")')
        self.open(new, workspace)
        if ratio:
            self.focus(name)
            self.do(f'hl.dsp.layout("splitratio {ratio} exact")')
        time.sleep(.3)

    # ---- the login restore

    def restore(self, action, state, **settings):
        """Start the restore program: start | save. Its session is kept in the
        folder `state`; settings are those of hl.plugin.<name>.restore()."""
        if settings:
            with open(f"{RUNTIME}/hypr/{self.signature}/hyprhome-restore.json", "w") as f:
                json.dump(settings, f)
        return subprocess.Popen([RESTORE, action], env=dict(self.env, HYPRHOME_RESTORE_STATE=state), start_new_session=True,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    # ---- the canvas

    def canvas(self, action, pause=1.2):
        """open | off | toggle, with a screen or "all"."""
        self.do(f'hl.plugin.hyprhome.canvas("{action}")')
        time.sleep(pause)

    def act(self, action, pause=.6):
        """A canvas action such as "search text"; True if it did something."""
        reply = self.ctl("eval", f'hl.plugin.hyprhome._dispatch("canvas", "{action}")')
        time.sleep(pause)
        return reply == "ok"

    def state(self):
        return json.loads(self.ctl("hyprhome"))

    def opened(self):
        return [s["monitor"] for s in self.state()["screens"]]

    def camera(self, screen):
        return next(s for s in self.state()["screens"] if s["monitor"] == screen)

    def shown_at(self, name, screen, fx=.5, fy=.5):
        """Where a point of a window (its middle by default) is on the screen."""
        m, (x, y, w, h), c = self.monitors[screen], self.camera(screen)["view"], self.windows()[name]
        return (int(m["x"] + (c["at"][0] + c["size"][0] * fx - x) / w * m["width"]),
                int(m["y"] + (c["at"][1] + c["size"][1] * fy - y) / h * m["height"]))

    # ---- mouse and keyboard

    def input(self, *commands):
        """See tests/tools/vpointer.c for the commands."""
        r = subprocess.run([f"{TOOLS}/vpointer", "1280", "720", "sleep", "250", *map(str, commands)],
                           env=self.env, capture_output=True, text=True, timeout=30)
        assert not r.returncode, r.stderr

    def cursor(self, point):
        self.do(f"hl.dsp.cursor.move({{ x = {int(point[0])}, y = {int(point[1])} }})")
        time.sleep(.2)

    def drag(self, start, *points):
        """SUPER + left-drag through the given screen positions."""
        self.cursor(start)
        steps, (x, y) = [], start
        for px, py in points:
            steps += ["rel", (px - x) / 20, (py - y) / 20, "sleep", 12] * 20
            x, y = px, py
        self.input("mods", SUPER, "sleep", 60, "down", "sleep", 80, *steps,
                   "sleep", 120, "up", "sleep", 60, "mods", 0)
        time.sleep(.5)

    # ---- what is on a screen

    def pixels(self, screen):
        """(width, height, RGB bytes)"""
        m, path = self.monitors[screen], f"{self.dir}/screen.ppm"
        subprocess.run(["grim", "-t", "ppm", "-o", screen, path], env=self.env, check=True)
        with open(path, "rb") as f:
            return m["width"], m["height"], f.read()[-m["width"] * m["height"] * 3:]

    def share(self, screen, color):
        """How much of a screen has this color, in percent."""
        _, _, data = self.pixels(screen)
        spots = range(0, len(data), 3 * 197)
        return round(100 * sum(close_to(data[i:i + 3], color) for i in spots) / len(spots))

    def box_of(self, screen, color):
        """The box (left, top, right, bottom) around everything of this color,
        leaving out the minimap in the bottom right corner."""
        w, h, data = self.pixels(screen)
        hits = [(x, y) for y in range(0, h, 3) for x in range(0, w, 3)
                if not (x > w - 280 and y > h - 190) and close_to(data[(y * w + x) * 3:(y * w + x) * 3 + 3], color, 24)]
        if hits:
            xs, ys = zip(*hits)
            return min(xs), min(ys), max(xs), max(ys)


def close_to(pixel, color, by=90):
    return all(abs(a - b) < by for a, b in zip(pixel, color))


def middle(client):
    return client["at"][0] + client["size"][0] // 2, client["at"][1] + client["size"][1] // 2


def wait(test, seconds):
    end = time.time() + seconds
    while time.time() < end:
        if found := test():
            return found
        time.sleep(.1)
    return None


def same(a, b):
    """Two results of places() are the same, give or take rounding."""
    return a.keys() == b.keys() and all(
        a[k][0] == b[k][0] and a[k][3] == b[k][3]
        and all(abs(x - y) <= 2 for x, y in zip(a[k][1] + a[k][2], b[k][1] + b[k][2])) for k in a)


failures = 0


def check(what, passed, seen=None):
    global failures
    failures += not passed
    print("PASS" if passed else "FAIL", what, "" if passed or seen is None else f"\n     {seen}", flush=True)


def known_bug(what, passed, seen=None):
    """A check that fails today. Turn it into check() once it is fixed."""
    print("FIXED, now make it a check():" if passed else "KNOWN BUG", what, "" if passed else f"\n     {seen}", flush=True)


def finish():
    print(f"{failures} failed" if failures else "all passed")
    sys.exit(bool(failures))
