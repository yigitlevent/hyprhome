"""Writes the clicks, scrolls and keys it gets to a file: events.py FILE"""
import sys

import gi
gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
from gi.repository import Gdk, GLib, Gtk

GLib.set_prgname("events")
log = open(sys.argv[1], "w", buffering=1)


def note(text):
    log.seek(0, 2)
    log.write(text + "\n")


window, box = Gtk.Window(title="events"), Gtk.EventBox()
window.add(box)
box.add_events(Gdk.EventMask.ALL_EVENTS_MASK)
box.connect("button-press-event", lambda _, e: note(f"press {e.button}"))
box.connect("button-release-event", lambda _, e: note(f"release {e.button}"))
box.connect("scroll-event", lambda *_: note("scroll"))
window.connect("key-press-event", lambda _, e: note(f"key {Gdk.keyval_name(e.keyval)}"))
window.show_all()
Gtk.main()
