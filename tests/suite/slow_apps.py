"""An app like Steam: a startup window first, its real one much later, then a
second window, which some apps have to be asked for.

usage: slow_apps.py itself|asked none|main|all   (how the second window opens,
                                                  and which canvases are open)"""
from desk import *

HOW, CANVASES = sys.argv[1], sys.argv[2]
NAME = f"slow-{HOW}-{CANVASES}"
WORK = f"{ROOT}/.build/test/{NAME}-session"
shutil.rmtree(WORK, ignore_errors=True)
os.makedirs(WORK)
SLOW, FRIENDS = f"python3 {APPS}/slow.py {HOW} {WORK}", f"python3 {APPS}/friends.py {WORK}"

# The same program, told about this app the way it knows about Steam.
with open(RESTORE) as f:
    source = f.read()
known = 'EXTRA_WINDOWS = {\n'
assert known in source
program = f"{WORK}/session-restore"
with open(program, "w") as f:
    f.write(source.replace(known, f'{known}    ("slowapp", "Friends List"): {FRIENDS.split()!r},\n'))
os.chmod(program, 0o755)


def places(d):
    return {c["title"] if c["class"] == "slowapp" else c["class"]:
            (c["workspace"]["name"], tuple(c["at"]), tuple(c["size"]), c["floating"]) for c in d.query("clients")}


def titles():
    with open(f"{WORK}/session.json") as f:
        return sorted(e["title"] if e["class"] == "slowapp" else e["class"] for e in json.load(f)["windows"])


with Desk(f"{NAME}-1") as d:
    for name, ws in (("a", 1), ("b", 2), ("c", 2), ("st", 4)):
        d.open(name, ws)
    d.open("slowapp", 4, SLOW)
    wait(lambda: "Slow" in places(d), 30)
    if HOW == "asked":
        d.do(f"hl.dsp.exec_cmd([[{FRIENDS}]], {{ workspace = '4 silent' }})")
    wait(lambda: "Friends List" in places(d), 20)
    time.sleep(1)
    address = {c["title"]: c["address"] for c in d.query("clients")}
    for title in ("Slow", "Friends List"):
        d.do(f"hl.dsp.window.move({{ workspace = '4', follow = false, window = 'address:{address[title]}' }})")
        time.sleep(.4)
    d.do(f"hl.dsp.focus({{ window = 'address:{address['Friends List']}' }})")
    d.do('hl.dsp.layout("splitratio 1.5 exact")')
    time.sleep(.6)
    want = places(d)
    subprocess.run([program, "save"], env=dict(d.env, SESSION_RESTORE_STATE=WORK), check=True)

with Desk(f"{NAME}-2") as d:
    env = dict(d.env, SESSION_RESTORE_STATE=WORK)
    started = subprocess.Popen([program, "start"], env=env, start_new_session=True,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if CANVASES != "none":
        time.sleep(3)
        d.do("hl.dsp.focus({ monitor = 'DP-1' })")
        d.canvas("open all" if CANVASES == "all" else "open DP-1")
    time.sleep(12)
    subprocess.run([program, "save"], env=env, capture_output=True)
    early = titles()
    check("logging out early keeps the late windows", sum("Slow" in t or t == "Friends List" for t in early) == 2, early)
    wait(lambda: all(places(d).get(t, ("",))[0] == "4" for t in ("Slow", "Friends List")), 35)
    time.sleep(3)
    now = places(d)
    check("late windows get to their workspace", all(now.get(t, ("",))[0] == "4" for t in ("Slow", "Friends List")), now)
    if CANVASES != "none":
        d.canvas("off all")
    wait(lambda: same(want, places(d)), 12)
    check("everything is back in place", same(want, places(d)), (want, places(d)))
    wait(lambda: titles() == sorted(want), 40)
    check("the saved session matches", titles() == sorted(want), titles())
    check("still running", d.alive())
    os.killpg(started.pid, signal.SIGTERM)
    with open(f"{WORK}/log") as f:
        print(f.read())
finish()
