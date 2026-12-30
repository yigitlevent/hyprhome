"""An empty canvas gets the focus when the pointer goes there, so apps and
launchers open on it."""
from desk import *

LUA = 'hl.bind("SUPER + Q", hl.dsp.exec_cmd("kitty --class console -o confirm_os_window_close=0 cat"))'

with Desk("empty", LUA) as d:
    def focused_screen():
        return next(m["name"] for m in d.query("monitors") if m["focused"])

    def press(key):
        d.input("mods", SUPER, "sleep", 60, "key", key, "sleep", 60, "mods", 0)

    def go(start, end):
        """Move the mouse from the middle of one screen to that of another."""
        a, b = middle_of(start), middle_of(end)
        d.cursor(a)
        d.input(*["rel", (b[0] - a[0]) / 40, 0, "sleep", 8] * 40)
        time.sleep(.3)

    def middle_of(screen):
        m = d.monitors[screen]
        return m["x"] + m["width"] // 2, m["y"] + m["height"] // 2

    d.open("other", 1)
    for what, screens in (("no canvas", None), ("one canvas", "DP-1"), ("a canvas on every screen", "all")):
        if screens:
            d.canvas(f"open {screens}")
        d.cursor(middle_of("DP-2"))
        d.focus("other")
        go("DP-2", "DP-1")
        check(f"[{what}] the empty screen under the pointer gets the focus", focused_screen() == "DP-1", focused_screen())
        press("q")
        wait(lambda: "console" in d.windows(), 5)
        time.sleep(.4)
        check(f"[{what}] a console opens there, with the focus", d.places()["console"][0] == "2" and d.focused() == "console", (d.places(), d.focused()))
        d.close("console")
        go("DP-1", "DP-2")
        check(f"[{what}] and back", focused_screen() == "DP-2" and d.focused() == "other", (focused_screen(), d.focused()))
        go("DP-2", "HDMI-A-2")
        check(f"[{what}] past it, to the screen after", focused_screen() == "HDMI-A-2", focused_screen())
        if screens:
            d.canvas("off all")
    check("still running", d.alive())
finish()
