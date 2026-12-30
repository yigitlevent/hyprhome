"""Searching the canvas finds a window; Enter picks it, Escape goes back."""
from desk import *

with Desk("search") as d:
    log = f"{d.dir}/events"
    for name, ws, title in (("mail", 2, "Inbox"), ("music", 2, "Some Song"), ("editor", 2, "main notes"), ("far", 1, "Inbox archive")):
        d.open(name, ws, f"kitty --class {name} --title '{title}' cat")
    before = d.places()
    d.focus("editor")
    d.canvas("open DP-1")

    d.act("search")
    d.input("type", "some")
    time.sleep(.4)
    check("typing selects the match", d.state()["selected"] == "Some Song", d.state())
    d.input("key", "Return")
    time.sleep(.8)
    check("Enter focuses it", d.focused() == "music", d.focused())

    d.act("search")
    d.input("type", "inbox")
    time.sleep(.4)
    check("only windows of this canvas are found", d.state()["selected"] == "Inbox", d.state())
    d.input("key", "Return")
    time.sleep(.8)
    check("Enter focuses that one", d.focused() == "mail", d.focused())

    d.act("search")
    d.input("type", "zzz")
    time.sleep(.4)
    print("     no match:", d.state()["selected"])
    d.input("key", "Escape", "sleep", 200, "key", "Escape")
    time.sleep(.8)
    check("Escape goes back to the window before", d.focused() == "mail", d.focused())
    check("finding by app name", d.act("search editor") and d.state()["selected"] == "main notes", d.state())
    d.input("key", "Escape", "sleep", 200, "key", "Escape")
    time.sleep(.6)

    d.canvas("off all")
    check("the layout is untouched", same(before, d.places()), d.places())

    # The key works without a canvas too: it opens one.
    d.focus("editor")
    d.input("mods", SUPER | CTRL, "sleep", 60, "key", "f", "sleep", 60, "mods", 0, "sleep", 900, "type", "some")
    time.sleep(.6)
    check("SUPER + CTRL + F opens the canvas and searches", d.state()["screens"] and d.state()["selected"] == "Some Song", d.state())
    d.input("key", "Return")
    time.sleep(.8)
    check("and Enter goes there", d.focused() == "music", d.focused())
    d.input("mods", SUPER | CTRL, "sleep", 60, "key", "g", "sleep", 60, "mods", 0)
    time.sleep(1.2)
    check("SUPER + CTRL + G closes it", not d.state()["screens"] and same(before, d.places()), d.state())
    d.open("events", 2, f"python3 {APPS}/events.py {log}")
    d.focus("events")
    d.input("type", "hi")
    time.sleep(.3)
    with open(log) as f:
        typed = f.read()
    check("keys go to the app again afterwards", "key h" in typed and "key i" in typed, typed)
    check("still running", d.alive())
finish()
