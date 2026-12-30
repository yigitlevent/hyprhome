"""Login restore: layouts are saved and brought back, also with a canvas open."""
from desk import *

STATE = f"{ROOT}/.build/test/restore-session"
shutil.rmtree(STATE, ignore_errors=True)


def session():
    with open(f"{STATE}/session.json") as f:
        return json.load(f)


def log():
    try:
        with open(f"{STATE}/log") as f:
            return f.read()
    except FileNotFoundError:
        return ""


with Desk("restore-1") as d:
    for name, ws in (("a", 2), ("b", 2), ("c", 2), ("e", 1), ("m", 3)):
        d.open(name, ws, f"kitty --class {name} -d /tmp zsh")
    tiled = d.places()
    mode = "hl.dsp.window.fullscreen({{ mode = 'maximized', action = '{}', {} }})"
    d.do(mode.format("set", d.target("b")))
    time.sleep(.4)
    maximized = d.places()
    d.canvas("open all")
    d.canvas("off all")
    check("a maximized window comes back maximized", same(maximized, d.places()), d.places())
    d.do(mode.format("unset", d.target("b")))
    time.sleep(.5)
    check("with the layout under it intact", same(tiled, d.places()), d.places())
    d.restore("save", STATE).wait()
    d.canvas("open all")
    d.restore("save", STATE).wait()
    saved = {e["class"]: (e["workspace"], tuple(e["at"]), tuple(e["size"]), e["floating"]) for e in session()["windows"]}
    check("saving with a canvas open keeps the tiled layout", same(tiled, saved), saved)
    os.kill(d.hypr.pid, signal.SIGTERM)
    try:
        code = d.hypr.wait(8)
    except subprocess.TimeoutExpired:
        code = "hangs"
    check("logging out with a canvas open", code in (0, -15, 143), code)

with Desk("restore-2") as d:
    program = d.restore("start", STATE)
    wait(lambda: len(d.clients()) == 5, 15)
    time.sleep(3)
    d.canvas("open all")
    check("restoring finishes with canvases open", wait(lambda: "restored" in log(), 40), log())
    time.sleep(1)
    now = session()
    check("the new session is saved", now["instance"] == d.signature and all(e["at"] for e in now["windows"]), now)
    d.canvas("off all")
    time.sleep(3)

    def shape(clients):
        return sorted((c["workspace"]["name"] if isinstance(c["workspace"], dict) else c["workspace"],
                       *[round(v / 10) for v in c["at"] + c["size"]]) for c in clients)
    want = sorted((p[0], *[round(v / 10) for v in p[1] + p[2]]) for p in tiled.values())
    check("every place is filled again", shape(d.clients()) == want, (want, shape(d.clients())))
    os.killpg(program.pid, signal.SIGTERM)
finish()
