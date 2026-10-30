import gi, sys
gi.require_version('Gtk', '3.0')
from gi.repository import Gtk
w = Gtk.Window(title="gtkhello")
b = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
for i in range(8): b.pack_start(Gtk.Button(label="Button %d" % i), False, False, 0)
b.pack_start(Gtk.Entry(), False, False, 0)
w.add(b); w.set_default_size(500, 400); w.connect("destroy", Gtk.main_quit); w.show_all(); Gtk.main()
