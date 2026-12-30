"""A GTK window (class: the first argument) with a dialog of its own."""
import sys

import gi
gi.require_version("Gtk", "3.0")
from gi.repository import GLib, Gtk

GLib.set_prgname(sys.argv[1])
window = Gtk.Window(title="main")
window.set_default_size(700, 500)
window.connect("destroy", Gtk.main_quit)
window.show_all()


def ask():
    dialog = Gtk.Dialog(title="dialog", transient_for=window, modal=True)
    dialog.set_default_size(313, 217)
    dialog.show_all()


GLib.timeout_add(1500, ask)
Gtk.main()
