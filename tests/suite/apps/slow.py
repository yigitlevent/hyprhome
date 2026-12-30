"""slow.py itself|asked DIR: a small startup window, 16 seconds later the real
one, and with "itself" a second one 4 seconds after that."""
import os
import sys

import gi
gi.require_version("Gtk", "3.0")
from gi.repository import GLib, Gtk

GLib.set_prgname("slowapp")
opens_friends = sys.argv[1] == "itself"
flag = f"{sys.argv[2]}/opens-friends"  # there is only ever one: see friends.py
if opens_friends:
    open(flag, "w").close()
elif os.path.exists(flag):
    os.remove(flag)


def window(title, splash=False):
    w = Gtk.Window(title=title, resizable=not splash)
    w.set_default_size(300, 200)
    w.add(Gtk.Label(label=title))
    w.show_all()
    return w


def ready():
    splash.destroy()
    window("Slow")
    if opens_friends:
        GLib.timeout_add(4000, lambda: bool(window("Friends List")) and False)
    return False


splash = window("Slow start", True)
GLib.timeout_add(16000, ready)
Gtk.main()
