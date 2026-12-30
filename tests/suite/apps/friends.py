"""friends.py DIR: asks the slow app for its second window."""
import os
import sys

if os.path.exists(f"{sys.argv[1]}/opens-friends"):
    sys.exit()  # like Steam, which never opens two

import gi
gi.require_version("Gtk", "3.0")
from gi.repository import GLib, Gtk

GLib.set_prgname("slowapp")
Gtk.Window(title="Friends List").show_all()
Gtk.main()
