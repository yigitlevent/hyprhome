#!/usr/bin/env python3
"""Reopen the last Hyprland session's windows after login.

  session-restore start     restore, then keep saving (run once at login)
  session-restore save      save now (run just before logging out)
  session-restore show      print what would be restored
  session-restore restore   restore into an empty session

State and log: ~/.local/state/session-restore/
"""

import difflib
import fcntl
import itertools
import json
import os
import re
import shlex
import shutil
import socket
import subprocess
import sys
import time

# ---------------------------------------------------------------- settings

# Programs that are started again inside kitty. Anything else that was running
# there is not: kitty just opens in the same folder. A list replaces the
# original command line; None repeats it.
TERMINAL_PROGRAMS = {
    "btop": None,
    "htop": None,
    "nvtop": None,
    "nvim": None,
    "vim": None,
    "yazi": None,
    "lazygit": None,
    "opencode": ["opencode", "--continue"],  # or the exact conversation, see below
    "claude": ["claude", "--continue"],
}

# Window class -> command, for apps whose own process can't be run directly.
COMMANDS = {
    "steam": ["steam"],
    "spotify": ["spotify-launcher"],
}

# Windows an app doesn't reopen by itself: (class, title) -> command that opens
# it, run once the app is up.
EXTRA_WINDOWS = {
    ("steam", "Friends List"): ["steam", "steam://open/friends"],
}

# Browsers bring back their own tabs, so links they were started with are dropped.
BROWSER = re.compile(r"firefox|librewolf|zen|chrom|brave|vivaldi", re.I)
CHROMIUM = re.compile(r"chrom|brave|vivaldi", re.I)

# Never saved: games, pickers, password and portal dialogs, private browsing.
SKIP_CLASS = re.compile(
    r"^(steam_app_.*|gamescope|rofi|fuzzel|hyprland-run|hyprpolkitagent|"
    r"org\.hyprland\..*|xdg-desktop-portal.*|org\.freedesktop\.impl\.portal.*|"
    r"xwaylandvideobridge|pinentry.*|gcr-prompter)$", re.I)
SKIP_TITLE = re.compile(r"private browsing|incognito|inprivate", re.I)

SAVE_EVERY = 15      # seconds between saves
RESTORE_LIMIT = 150  # stop waiting for slow apps after this long
QUIET = 10           # restored once nothing has changed for this long
LATE = 600           # keep placing windows that turn up late for this long,
LATE_QUIET = 180     # or until all are here and nothing changed for this long
SPLASH = 60          # a window that closes this soon was only a startup window
EXTRA_WAIT = 4       # seconds an app gets to reopen its other windows itself
SETTLE = 30          # window titles can still change what is what for this long

# ------------------------------------------------------------------- paths

STATE = os.environ.get("SESSION_RESTORE_STATE") or os.path.expanduser(
    "~/.local/state/session-restore")
SESSION = os.path.join(STATE, "session.json")
PREVIOUS = os.path.join(STATE, "session.previous.json")
LOG = os.path.join(STATE, "log")
INSTANCE = os.environ.get("HYPRLAND_INSTANCE_SIGNATURE", "")
RUNTIME = os.path.join(os.environ.get("XDG_RUNTIME_DIR", "/tmp"), "hypr", INSTANCE)
LOCK = os.path.join(RUNTIME, "session-restore.lock")
BUSY = os.path.join(RUNTIME, "session-restore.busy")
TAG = "SESSION_RESTORE_ID"
PARKING = "special:session-restore"


def log(message):
    line = f"{time.strftime('%F %T')} {message}"
    if sys.stdout.isatty():
        print(line)
    with open(LOG, "a") as f:
        f.write(line + "\n")


# ---------------------------------------------------------------- hyprland

def request(command):
    """Raises OSError once Hyprland is gone."""
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
        s.settimeout(3)
        s.connect(os.path.join(RUNTIME, ".socket.sock"))
        s.sendall(command.encode())
        out = b""
        while chunk := s.recv(65536):
            out += chunk
    return out.decode("utf-8", "replace")


def query(what):
    return json.loads(request("j/" + what))


def lua(text):
    text = str(text).replace("\\", "\\\\").replace('"', '\\"')
    return '"' + text.replace("\n", "\\n").replace("\r", "\\r") + '"'


def dispatch(code):
    reply = request("dispatch " + code).strip()
    if reply != "ok":
        log(f"  ! {code} -> {reply}")
    return reply == "ok"


def move(address, workspace):
    return dispatch(f"hl.dsp.window.move({{ workspace = {lua(workspace)}, "
                    f"follow = false, window = {lua('address:' + address)} }})")


def focus(address):
    dispatch(f"hl.dsp.focus({{ window = {lua('address:' + address)} }})")
    return query("activewindow").get("address") == address


def canvas_workspaces():
    """Workspaces shown on a monitor with an open canvas. It floats their
    windows, so the positions seen there are not the real layout."""
    try:
        screens = {s["monitor"] for s in json.loads(request("spatialoverview"))["screens"]}
    except (ValueError, KeyError, TypeError):
        return set()  # no canvas plugin
    if not screens:
        return set()
    return {workspace_of({"workspace": w}) for w in query("workspaces")
            if w.get("monitor") in screens}


def rehome(address, workspace):
    """Move a window while a canvas is open. A plain move would be undone when
    the canvas closes."""
    if not workspace.isdigit():
        return False
    return request('eval hl.plugin.spatialoverview._dispatch("canvas", '
                   f'"rehome {address} {workspace}")').strip() == "ok"


def workspace_of(client):
    ws = client["workspace"]
    name = ws.get("name", "")
    if name.startswith("special") or name == str(ws.get("id")):
        return name
    return "name:" + name


def windows():
    return [c for c in query("clients")
            if c.get("mapped") and c.get("pid", 0) > 0 and c.get("class")
            and not SKIP_CLASS.match(c["class"])
            and not SKIP_TITLE.search(c.get("title", ""))]


# --------------------------------------------------------------- processes

def read(path):
    try:
        with open(path, "rb") as f:
            return f.read().decode("utf-8", "replace")
    except OSError:
        return ""


def argv_of(pid):
    argv = [a for a in read(f"/proc/{pid}/cmdline").split("\0") if a]
    # Electron and Chromium rewrite their command line into a single string.
    if len(argv) == 1 and " " in argv[0] and not os.path.exists(argv[0]):
        try:
            argv = shlex.split(argv[0])
        except ValueError:
            argv = argv[0].split()
    return argv


def environ_of(pid):
    return dict(v.split("=", 1) for v in read(f"/proc/{pid}/environ").split("\0")
                if "=" in v)


def children(pid):
    try:
        tasks = os.listdir(f"/proc/{pid}/task")
    except OSError:
        return []
    return [int(c) for t in tasks
            for c in read(f"/proc/{pid}/task/{t}/children").split()]


def name_of(pid):
    return read(f"/proc/{pid}/comm").strip()


def cwd_of(pid):
    try:
        path = os.readlink(f"/proc/{pid}/cwd")
    except OSError:
        return None
    return path if os.path.isdir(path) else None


def opencode_command(title, folder):
    """Reopen the conversation named in the window title ("OC | name")."""
    if not title.startswith("OC | "):
        return ["opencode"]  # nothing has been said in it yet
    name = title[5:].strip()
    start = re.sub(r"(\.\.\.|…)$", "", name)  # long names are cut short
    try:
        out = subprocess.run(["opencode", "session", "list", "--format", "json"],
                             cwd=folder, capture_output=True, text=True, timeout=3)
        found = [s["id"] for s in json.loads(out.stdout)
                 if s["title"] == name or (start != name and s["title"].startswith(start))]
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError):
        found = []
    if found:
        return ["opencode", "--session", found[0]]
    return TERMINAL_PROGRAMS["opencode"]


def terminal_state(pid, title):
    """(folder, program, its command) for a kitty window."""
    home = os.path.expanduser("~")
    direct = [c for c in children(pid) if name_of(c) != "kitten"]
    shell = next((c for c in direct if name_of(c) in ("zsh", "bash", "fish", "sh")), None)
    for proc in (children(shell) if shell else []) + direct:
        name = name_of(proc)
        if name in TERMINAL_PROGRAMS:
            folder = cwd_of(proc) or home
            if name == "opencode":
                return folder, name, opencode_command(title, folder)
            return folder, name, TERMINAL_PROGRAMS[name] or [name] + argv_of(proc)[1:]
    return (cwd_of(shell) if shell else None) or home, None, None


def kitty_command(folder, command):
    if not command:
        return ["kitty", "-d", folder]
    # Quitting the program leaves a normal shell behind.
    shell = os.environ.get("SHELL", "/bin/sh")
    return ["kitty", "-d", folder, shell, "-ic", f"{shlex.join(command)}; exec {shell}"]


def app_command(client):
    pid = client["pid"]
    if client["class"] in COMMANDS:
        return COMMANDS[client["class"]]
    for line in read(f"/proc/{pid}/root/.flatpak-info").splitlines():
        if line.startswith("name="):
            return ["flatpak", "run", line[5:]]
    appimage = environ_of(pid).get("APPIMAGE")
    if appimage and os.path.exists(appimage) and "/.mount_" in " ".join(argv_of(pid)[:1]):
        return [appimage]
    argv = [a for a in argv_of(pid) if a != "--gapplication-service"]
    if argv and BROWSER.search(client["class"]):
        argv = [argv[0]] + [a for a in argv[1:] if a.startswith("--app=") or not
                            ("://" in a or a in ("--new-window", "--new-tab", "-new-window",
                                                 "-new-tab", "-url", "--url", "-osint"))]
        if CHROMIUM.search(client["class"]) and "--restore-last-session" not in argv:
            argv.append("--restore-last-session")
    if argv and shutil.which(argv[0]) and not argv[0].startswith("."):
        return argv
    return None


# -------------------------------------------------------------------- save

def load():
    try:
        with open(SESSION) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def snapshot(pending=None):
    entries = []
    last = load()
    known = {}
    if last.get("instance") == INSTANCE:
        known = {e["address"]: e for e in last["windows"] if e.get("address")}
        if pending is None:
            # Still starting: remembered even if you log out before they are here.
            pending = [e for e in last["windows"] if e.get("until", 0) > time.time()]
    canvases = canvas_workspaces()
    for c in windows():
        before = known.get(c["address"])
        if before and before.get("id") not in (None, c.get("stableId")):
            before = None  # another window at a reused address
        entry = {
            "address": c["address"],
            "id": c.get("stableId"),
            "process": c["pid"],
            "class": c["class"],
            "title": c.get("title", ""),
            "workspace": workspace_of(c),
            "at": c["at"],
            "size": c["size"],
            "floating": c["floating"],
            "pinned": c.get("pinned", False),
            "fullscreen": c.get("fullscreen", 0),
        }
        if entry["workspace"] in canvases:
            # Keep the layout from before the canvas; windows that are new there
            # have none yet.
            entry.update({k: before[k] for k in
                          ("at", "size", "floating", "pinned", "fullscreen")}
                         if before and before["workspace"] == entry["workspace"] else
                         {"at": None, "size": None, "floating": False,
                          "pinned": False, "fullscreen": 0})
        if c["class"] == "kitty":
            if before and "opencode --session" in " ".join(before["command"] or []) \
                    and before["title"] == entry["title"] \
                    and "opencode" in [name_of(p) for s in children(c["pid"]) for p in children(s)]:
                # Same conversation as last time: no need to look it up again.
                entry["run"], entry["command"] = before["run"], before["command"]
            else:
                folder, entry["run"], command = terminal_state(c["pid"], entry["title"])
                entry["command"] = kitty_command(folder, command)
        else:
            entry["command"] = app_command(c)
        entries.append(entry)
    return entries + (pending or [])


def write(entries):
    tmp = SESSION + ".tmp"
    with open(tmp, "w") as f:
        json.dump({"instance": INSTANCE, "saved": time.strftime("%F %T"),
                   "windows": entries}, f, indent=1)
    os.replace(tmp, SESSION)


def restoring():
    pid = read(BUSY).strip()
    return bool(pid) and os.path.exists(f"/proc/{pid}")


def keep_saving(late=None):
    last = None
    while True:
        try:
            if late and late.watch():
                last = None
            entries = snapshot(late.pending() if late else None)
            # Save only what has been open for two rounds in a row, so windows
            # closing one by one during a shutdown don't replace the session.
            current = {e["address"] for e in entries if e["address"]}
            if current == last:
                write(entries)
            last = current
        except OSError:
            if not os.path.exists(os.path.join(RUNTIME, ".socket.sock")):
                return
            try:
                request("version")
            except OSError:
                return  # Hyprland has exited
        except (ValueError, KeyError) as e:
            log(f"save failed: {e!r}")
        if not (late and late.active()):
            late = None
            time.sleep(SAVE_EVERY)


# ------------------------------------------------------------------ layout

def beside(entries, workspace):
    """A made-up rectangle to the right of everything tiled on a workspace."""
    rects = [e["at"] + e["size"] for e in entries
             if e["workspace"] == workspace and not e["floating"] and e["at"]]
    if not rects:
        return [0, 0], [1000, 1000]
    left, top = min(r[0] for r in rects), min(r[1] for r in rects)
    right = max(r[0] + r[2] for r in rects)
    bottom = max(r[1] + r[3] for r in rects)
    return [right + 10, top], [right - left, bottom - top]


def tree_of(tiles):
    """Rebuild the split tree from [(rect, address)]; None if they overlap."""
    if len(tiles) == 1:
        return tiles[0][1]
    for axis in (0, 1):
        ordered = sorted(tiles, key=lambda t: t[0][axis])
        for k in range(1, len(ordered)):
            first, second = ordered[:k], ordered[k:]
            start = ordered[0][0][axis]
            cut = max(r[axis] + r[axis + 2] for r, _ in first)
            resume = min(r[axis] for r, _ in second)
            end = max(r[axis] + r[axis + 2] for r, _ in second)
            if cut > resume:
                continue
            a, b = tree_of(first), tree_of(second)
            if a is None or b is None:
                continue
            ratio = 2 * ((cut + resume) / 2 - start) / max(end - start, 1)
            return {"side": "rd"[axis], "ratio": ratio, "first": a, "second": b}
    return None


def leaf(node):
    while isinstance(node, dict):
        node = node["first"]
    return node


def arrange(workspace, tiles):
    """Put the tiled windows of one workspace back in their places."""
    live = {c["address"]: c for c in windows()}
    here = {a for a, c in live.items()
            if workspace_of(c) == workspace and not c["floating"]}
    addresses = {a for _, a in tiles}
    if len(tiles) < 2:
        return
    if here != addresses:
        log(f"workspace {workspace}: other windows are open there, layout left alone")
        return
    if all(abs(x - y) <= 8 for r, a in tiles
           for x, y in zip(r, live[a]["at"] + live[a]["size"])):
        return
    tree = tree_of(tiles)
    layout = next((w.get("tiledLayout") for w in query("workspaces")
                   if w["name"] == workspace), None)
    if tree is None or layout != "dwindle":
        log(f"workspace {workspace}: can't rebuild this layout, left alone")
        return

    before = query("activewindow").get("address")
    cursor = query("cursorpos")

    def split(node):
        if not isinstance(node, dict):
            return
        a, b = leaf(node["first"]), leaf(node["second"])
        if focus(a):
            dispatch(f"hl.dsp.layout({lua('preselect ' + node['side'])})")
        move(b, workspace)
        time.sleep(0.05)
        if abs(node["ratio"] - 1) > 0.01 and focus(a):
            ratio = min(max(node["ratio"], 0.1), 1.9)
            dispatch(f"hl.dsp.layout({lua(f'splitratio {ratio:.4f} exact')})")
        split(node["first"])
        split(node["second"])

    try:
        for a in addresses:
            move(a, PARKING)
        time.sleep(0.1)
        move(leaf(tree), workspace)
        time.sleep(0.05)
        split(tree)
    finally:
        # Whatever happens, no window stays parked.
        for c in windows():
            if workspace_of(c) == PARKING:
                move(c["address"], workspace)
        if before:
            focus(before)
        dispatch(f"hl.dsp.cursor.move({{ x = {cursor['x']}, y = {cursor['y']} }})")
    log(f"workspace {workspace}: arranged {len(tiles)} windows")


# ----------------------------------------------------------------- restore

def similar(entry, client):
    def clean(title):
        return re.sub(r"\s+[—-]\s+[^—-]*$|^\(\d+\)\s*", "", title).lower()
    return difflib.SequenceMatcher(
        None, clean(entry["title"]), clean(client.get("title", ""))).ratio()


def place(entry, client, canvases):
    address = client["address"]
    if canvases:
        if not rehome(address, entry["workspace"]):
            move(address, entry["workspace"])
        client = next((c for c in windows() if c["address"] == address), client)
    elif workspace_of(client) != entry["workspace"]:
        move(address, entry["workspace"])
    if not entry["floating"] or entry["workspace"] in canvases:
        return
    target = lua("address:" + address)
    if not client["floating"]:
        dispatch(f'hl.dsp.window.float({{ action = "enable", window = {target} }})')
    (x, y), (w, h) = entry["at"], entry["size"]
    dispatch(f"hl.dsp.window.resize({{ x = {w}, y = {h}, window = {target} }})")
    dispatch(f"hl.dsp.window.move({{ x = {x}, y = {y}, window = {target} }})")
    if entry["pinned"] and not client.get("pinned"):
        dispatch(f'hl.dsp.window.pin({{ action = "enable", window = {target} }})')


def match(entries, clients, claimed, since, canvases):
    """Update claimed {entry index: address}; returns entries to (re)place.
    since: {address: when it was first claimed}."""
    live = {c["address"]: c for c in clients}
    for i in [i for i, a in claimed.items() if a not in live]:
        del claimed[i]  # e.g. a splash screen that has closed
    fresh = []
    for c in clients:
        if c["address"] in claimed.values():
            continue
        tag = environ_of(c["pid"]).get(TAG)
        free = [i for i in range(len(entries)) if i not in claimed
                # A dialog that floats is not the tiled window we wait for.
                # (On a canvas everything floats.)
                and (workspace_of(c) in canvases or entries[i]["floating"]
                     or not c["floating"])]
        options = [i for i in free if tag == entries[i]["tag"]
                   and c["class"] == entries[i]["class"]]
        if not options and c["class"] != "kitty":
            # Handed over to another process, so the tag is lost.
            options = [i for i in free if c["class"] == entries[i]["class"]]
        if options:
            best = max(options, key=lambda i: similar(entries[i], c))
            claimed[best] = c["address"]
            since.setdefault(c["address"], time.time())
            fresh.append(best)

    # Several windows of one app: titles often only settle after a while, and
    # the place of one that is still missing may be the better fit.
    groups = {}
    for i, e in enumerate(entries):
        groups.setdefault((e["tag"], e["class"]), []).append(i)
    for group in groups.values():
        moving = [i for i in group if i in claimed
                  and time.time() - since[claimed[i]] < SETTLE]
        spots = moving + [i for i in group if i not in claimed]
        if not moving or not 2 <= len(spots) <= 6:
            continue
        held = [claimed[i] for i in moving]
        score = {(i, a): similar(entries[i], live[a]) for i in spots for a in held}

        def total(order):
            return sum(score[i, a] for i, a in zip(order, held))
        best = max(itertools.permutations(spots, len(held)), key=total)
        if total(best) > total(moving) + 0.3:
            for i in moving:
                del claimed[i]
            for i, address in zip(best, held):
                claimed[i] = address
            fresh = [i for i in fresh if i not in moving] + list(best)
    return fresh


class Restore:
    """Reopens the saved windows and puts each where it was."""

    def __init__(self):
        entries = load().get("windows", [])
        for e in entries:
            e.pop("until", None)
            if not e["at"]:  # opened on the canvas, so it never had a place
                e["at"], e["size"] = beside([x for x in entries if x is not e],
                                            e["workspace"])
            # One launch per process; apps with a fixed command are one app.
            e["tag"] = e["class"] if e["class"] in COMMANDS else str(e["process"])
        self.launches = {}
        for e in entries:
            self.launches.setdefault(e["tag"], e)
        for tag, e in list(self.launches.items()):
            if not e["command"]:
                log(f"no way to reopen {e['class']} ({e['title']})")
                del self.launches[tag]
        self.entries = [e for e in entries if e["tag"] in self.launches]
        self.ignore = {c["address"] for c in windows()}
        self.claimed, self.since, self.arranged = {}, {}, {}
        self.ids = {}  # address -> Hyprland's own number for that window
        self.given_up = set()  # closed by the user: nobody waits for these
        self.asked = set()     # extra windows that were opened with a command
        self.began = self.changed = time.time()
        self.seen = None
        self.busy = {}  # workspace -> (windows there, when that last changed)

    def tiled(self, workspace):
        return [i for i, e in enumerate(self.entries) if e["workspace"] == workspace
                and not e["floating"] and i not in self.given_up]

    def places(self, workspace):
        return tuple(self.claimed.get(i) for i in self.tiled(workspace))

    def arrange(self, workspace):
        arrange(workspace, [(self.entries[i]["at"] + self.entries[i]["size"],
                             self.claimed[i])
                            for i in self.tiled(workspace) if i in self.claimed])
        self.arranged[workspace] = self.places(workspace)

    def settled(self, workspace, clients):
        """Nothing has changed on this workspace for a moment, whatever slow
        apps on other workspaces are doing."""
        here = {c["address"] for c in clients if workspace_of(c) == workspace}
        before, when = self.busy.get(workspace, (None, 0))
        if here != before:
            when = time.time()
            self.busy[workspace] = here, when
        # Which of an app's windows is which only shows once they have titles.
        tags = [e["tag"] for e in self.entries]
        unsure = any(tags.count(self.entries[i]["tag"]) > 1 for i in self.tiled(workspace))
        return time.time() - when > (1.5 if unsure else 0.4)

    def step(self):
        """Place windows that have turned up. True if there were any."""
        clients = [c for c in windows() if c["address"] not in self.ignore]
        live = {c["address"]: c for c in clients}
        if set(live) != self.seen:
            self.seen, self.changed = set(live), time.time()
        # A new window can get the address of one that has just closed.
        for i, a in list(self.claimed.items()):
            if a in live and live[a].get("stableId") != self.ids.get(a):
                del self.claimed[i], self.since[a]
        canvases = canvas_workspaces()
        fresh = match(self.entries, clients, self.claimed, self.since, canvases)
        self.given_up -= set(self.claimed)
        self.ids = {a: live[a].get("stableId") for a in self.claimed.values()}
        for i in fresh:
            place(self.entries[i], live[self.claimed[i]], canvases)
            self.changed = time.time()
        for i in self.missing():
            e = self.entries[i]
            command = EXTRA_WINDOWS.get((e["class"], e["title"]))
            up = [self.since[a] for j, a in self.claimed.items()
                  if self.entries[j]["tag"] == e["tag"]]
            if command and i not in self.asked and up and time.time() - max(up) > EXTRA_WAIT:
                self.asked.add(i)
                self.changed = time.time()
                dispatch(f"hl.dsp.exec_cmd({lua(shlex.join(command))}, "
                         f"{{ workspace = {lua(e['workspace'] + ' silent')} }})")
        # Arrange each workspace once all of its windows are there. One on a
        # canvas has to wait until that closes.
        if fresh:
            return True
        for ws in {e["workspace"] for e in self.entries} - canvases:
            have = self.places(ws)
            if self.settled(ws, clients) and have and None not in have \
                    and self.arranged.get(ws) != have:
                self.arrange(ws)
        return bool(fresh)

    def run(self):
        """The main part: until every app has opened and things are quiet."""
        log(f"restoring {len(self.entries)} windows")
        for tag, e in self.launches.items():
            command = shlex.join(["env", f"{TAG}={tag}"] + e["command"])
            dispatch(f"hl.dsp.exec_cmd({lua(command)}, "
                     f"{{ workspace = {lua(e['workspace'] + ' silent')} }})")
        while time.time() - self.began < RESTORE_LIMIT:
            time.sleep(0.2)
            self.step()
            here = {self.entries[i]["tag"] for i in self.claimed}
            if time.time() - self.changed > QUIET and here >= set(self.launches):
                break
        # Workspaces where something is still missing: arrange what is there.
        canvases = canvas_workspaces()
        for ws in {e["workspace"] for e in self.entries} - set(self.arranged) - canvases:
            self.arrange(ws)
        for i, address in self.claimed.items():
            e = self.entries[i]
            if e["fullscreen"] and e["workspace"] not in canvases:
                mode = "fullscreen" if e["fullscreen"] & 2 else "maximized"
                dispatch(f'hl.dsp.window.fullscreen({{ mode = "{mode}", action = "set", '
                         f"window = {lua('address:' + address)} }})")
        self.save()
        for i, e in enumerate(self.entries):
            if i not in self.claimed:
                log(f"still waiting for {e['class']} ({e['title']}) on {e['workspace']}")
        log(f"restored {len(self.claimed)} of {len(self.entries)} "
            f"in {time.time() - self.began:.0f}s")

    # Some apps take their time or open in steps (Steam updates itself, shows a
    # small window, then its real one). Those are placed when they turn up.

    def missing(self):
        return [i for i in range(len(self.entries))
                if i not in self.claimed and i not in self.given_up]

    def active(self):
        return time.time() - self.began < LATE and (
            bool(self.missing()) or time.time() - self.changed < LATE_QUIET)

    def pending(self):
        """Saved places of windows that have not turned up yet."""
        if not self.active():
            return []
        pids = {c["address"]: c["pid"] for c in windows()}
        app = {self.entries[i]["tag"]: pids.get(a) for i, a in self.claimed.items()}
        return [{**{k: v for k, v in self.entries[i].items() if k != "tag"},
                 "address": None, "until": self.began + LATE,
                 "process": app.get(self.entries[i]["tag"]) or self.entries[i]["process"]}
                for i in self.missing()]

    def save(self):
        """Store the intended places: a canvas hides the real layout."""
        pids = {c["address"]: c["pid"] for c in windows()}
        write([{**{k: v for k, v in self.entries[i].items() if k != "tag"},
                "address": a, "id": self.ids.get(a), "process": pids[a]}
               for i, a in self.claimed.items() if a in pids] + self.pending())

    def watch(self):
        """Place latecomers until the next save is due. True if any came."""
        end, placed = time.time() + SAVE_EVERY, False
        while self.active() and time.time() < end:
            before = dict(self.claimed)
            if self.step():
                for i, a in self.claimed.items():
                    if a not in before.values():
                        e = self.entries[i]
                        log(f"placed late: {e['class']} ({e['title']}) on {e['workspace']}")
                self.save()
                placed = True
            for i in set(before) - set(self.claimed):
                if time.time() - self.since[before[i]] > SPLASH:
                    self.given_up.add(i)
                    ws = self.entries[i]["workspace"]
                    self.arranged[ws] = self.places(ws)  # leave the rest as it is
            time.sleep(0.4)
        return placed


def guarded_restore():
    """Restore while telling `save` not to store the half-restored desktop."""
    with open(BUSY, "w") as f:
        f.write(str(os.getpid()))
    try:
        if os.path.exists(SESSION):
            shutil.copy2(SESSION, PREVIOUS)
        late = Restore()
        late.run()
        return late
    except OSError:
        raise
    except Exception as e:  # never let a bug here stop the saving
        log(f"restore failed: {e!r}")
    finally:
        try:
            os.remove(BUSY)
        except OSError:
            pass


def main():
    action = sys.argv[1] if len(sys.argv) > 1 else ""
    if action not in ("start", "save", "show", "restore"):
        sys.exit(__doc__.strip())
    os.umask(0o077)  # window titles are nobody else's business
    os.makedirs(STATE, exist_ok=True)

    if action == "show":
        session = load()
        print("saved", session.get("saved", "never"))
        for e in session.get("windows", []):
            print(f"  {e['workspace']:<4} {e['class']:<12} {e['title'][:40]:<40} "
                  f"{shlex.join(e['command'] or ['(cannot be reopened)'])}")
    elif not INSTANCE:
        sys.exit("Hyprland is not running here")
    elif action == "save":
        if restoring():
            sys.exit("still restoring, kept the previous session")
        write(snapshot())
    else:
        lock = open(LOCK, "w")
        if action == "start":
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except OSError:
                sys.exit("already running")
            time.sleep(2)  # let the monitors and the bar settle
        elif windows():
            sys.exit("windows are already open")
        late = None
        # A session saved by this very Hyprland is still open: nothing to reopen.
        if action != "start" or load().get("instance") != INSTANCE:
            late = guarded_restore()
        if action == "start":
            keep_saving(late)


if __name__ == "__main__":
    main()
