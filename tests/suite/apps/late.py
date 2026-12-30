"""late.py CLASS SECONDS: a window that opens after so many seconds. With
"never" it runs without one, with "crash" it stops right away."""
import sys
import time

import gi
gi.require_version("Gtk", "3.0")
from gi.repository import GLib, Gtk

if sys.argv[2] == "crash":
    sys.exit(1)
GLib.set_prgname(sys.argv[1])
if sys.argv[2] != "never":
    time.sleep(float(sys.argv[2]))
    w = Gtk.Window(title=sys.argv[1])
    w.set_default_size(300, 200)
    w.show_all()
Gtk.main()
