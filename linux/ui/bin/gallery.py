#!/usr/bin/env python3
"""TabletGlass widget gallery: visual test of tablet-ios.css (and a reference for app authors).
usage: gallery.py [--dark] [--alert]"""
import sys
import gi
gi.require_version("Gtk", "3.0")
from gi.repository import Gtk, Gdk

css = Gtk.CssProvider()
css.load_from_path("/root/ui/tablet-ios.css")
Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), css, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
if "--dark" in sys.argv:
    d = Gtk.CssProvider(); d.load_from_path("/root/ui/tablet-ios-dark.css")
    Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), d, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION + 1)


def cls(w, *names):
    for n in names:
        w.get_style_context().add_class(n)
    return w


def row(title, detail=None, widget=None, subtitle=None, chevron=False):
    r = Gtk.ListBoxRow(); r.set_activatable(True)
    b = Gtk.Box(spacing=10); b.set_margin_top(4); b.set_margin_bottom(4)
    t = Gtk.Box(orientation=Gtk.Orientation.VERTICAL); t.set_valign(Gtk.Align.CENTER)
    t.pack_start(cls(Gtk.Label(label=title, xalign=0), "list-row-title"), False, False, 0)
    if subtitle:
        t.pack_start(cls(Gtk.Label(label=subtitle, xalign=0), "list-row-subtitle"), False, False, 0)
    b.pack_start(t, True, True, 0)
    if detail:
        b.pack_start(cls(Gtk.Label(label=detail), "list-row-detail"), False, False, 0)
    if widget:
        widget.set_valign(Gtk.Align.CENTER); b.pack_start(widget, False, False, 0)
    if chevron:
        b.pack_start(cls(Gtk.Label(label="›"), "list-row-chevron", "title-3"), False, False, 0)
    r.add(b)
    return r


w = Gtk.Window(title="Gallery")
w.set_default_size(1280, 752)
hb = Gtk.HeaderBar(); hb.set_show_close_button(False); hb.set_title("Settings"); hb.set_subtitle("TabletGlass")
back = cls(Gtk.Button(label="\u2039"), "glass", "circular")
hb.pack_start(back)
hb.pack_end(cls(Gtk.Button(label="Done"), "suggested-action"))
w.set_titlebar(hb)

sc = Gtk.ScrolledWindow(); w.add(sc)
outer = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=24); outer.set_margin_start(24); outer.set_margin_end(24)
sc.add(outer)

left = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0); outer.pack_start(left, True, True, 0)
left.pack_start(cls(Gtk.Label(label="General", xalign=0), "large-title", "large-title-area"), False, False, 0)
left.pack_start(cls(Gtk.Label(label="CONNECTIVITY", xalign=0), "section-header", "small"), False, False, 0)
lb = cls(Gtk.ListBox(), "inset-list"); lb.set_selection_mode(Gtk.SelectionMode.NONE)
sw = Gtk.Switch(); sw.set_active(True)
lb.add(row("Wi-Fi", widget=sw))
lb.add(row("Bluetooth", widget=Gtk.Switch()))
lb.add(row("Network", "HomeNet", chevron=True))
lb.add(row("Battery", "81%", subtitle="Last charged 2h ago", chevron=True))
left.pack_start(lb, False, False, 0)
left.pack_start(cls(Gtk.Label(label="Display", xalign=0), "section-header"), False, False, 0)
lb2 = cls(Gtk.ListBox(), "inset-list"); lb2.set_selection_mode(Gtk.SelectionMode.NONE)
sc1 = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0, 100, 1); sc1.set_value(60); sc1.set_draw_value(False); sc1.set_size_request(300, -1)
lb2.add(row("Brightness", widget=sc1))
seg = cls(Gtk.Box(), "segmented")
first = None
for n in ("Light", "Dark", "Auto"):
    rb = Gtk.RadioButton.new_with_label_from_widget(first, n); rb.set_mode(False); first = first or rb; seg.pack_start(rb, False, False, 0)
lb2.add(row("Appearance", widget=seg))
left.pack_start(lb2, False, False, 0)
left.pack_start(cls(Gtk.Label(label="Changes apply to all apps.", xalign=0), "section-footer"), False, False, 0)

right = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=14); outer.pack_start(right, True, True, 0)
right.set_margin_top(20)
right.pack_start(cls(Gtk.Label(label="Controls", xalign=0), "title-2"), False, False, 0)
e = cls(Gtk.Entry(), "search"); e.set_placeholder_text("Search"); right.pack_start(e, False, False, 0)
e2 = Gtk.Entry(); e2.set_placeholder_text("Name"); right.pack_start(e2, False, False, 0)
bb = Gtk.Box(spacing=10)
bb.pack_start(cls(Gtk.Button(label="Primary"), "suggested-action", "large"), False, False, 0)
bb.pack_start(cls(Gtk.Button(label="Tinted"), "tinted", "large"), False, False, 0)
bb.pack_start(cls(Gtk.Button(label="Gray"), "large"), False, False, 0)
bb.pack_start(cls(Gtk.Button(label="Delete"), "destructive-action", "large"), False, False, 0)
right.pack_start(bb, False, False, 0)
bb2 = Gtk.Box(spacing=10)
bb2.pack_start(cls(Gtk.Button(label="Plain"), "flat"), False, False, 0)
bb2.pack_start(Gtk.Button(label="Small"), False, False, 0)
bb2.pack_start(cls(Gtk.Button(label="+"), "glass", "circular"), False, False, 0)
cb = Gtk.CheckButton(label="Remember"); cb.set_active(True); bb2.pack_start(cb, False, False, 0)
right.pack_start(bb2, False, False, 0)
st = Gtk.Stack(); ss = Gtk.StackSwitcher(); ss.set_stack(st)
for n in ("Day", "Week", "Month", "Year"):
    st.add_titled(Gtk.Label(label=n), n.lower(), n)
right.pack_start(ss, False, False, 0)
pb = Gtk.ProgressBar(); pb.set_fraction(0.62); right.pack_start(pb, False, False, 0)
card = cls(Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4), "card")
card.pack_start(cls(Gtk.Label(label="Card title", xalign=0), "headline"), False, False, 0)
card.pack_start(cls(Gtk.Label(label="Secondary text in a grouped card.", xalign=0), "subheadline", "dim-label"), False, False, 0)
right.pack_start(card, False, False, 0)

w.connect("destroy", Gtk.main_quit)
w.show_all()
if "--alert" in sys.argv:
    dlg = Gtk.MessageDialog(transient_for=w, modal=True, message_type=Gtk.MessageType.OTHER,
                            buttons=Gtk.ButtonsType.NONE, text="A Short Title Is Best")
    dlg.format_secondary_text("A description should be a short, complete sentence.")
    dlg.add_button("Secondary", 1); b = dlg.add_button("Primary", 2); b.get_style_context().add_class("suggested-action")
    dlg.connect("response", lambda d, r: d.destroy())
    dlg.show_all()
Gtk.main()
