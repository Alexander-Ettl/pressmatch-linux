#!/usr/bin/env python3
"""Kilit ekranındaki parmak izi penceresinin yerini ve boyutunu ayarlar.
Sürükle: taşı · tekerlek ya da +/-: boyut · oklar: 1 px (Shift: 10 px) · Enter: kaydet · Esc: vazgeç"""
import json, math, os, sys
import cairo, gi
import numpy as np
gi.require_version('Gtk', '4.0')
gi.require_version('Gdk', '4.0')
gi.require_version('GdkPixbuf', '2.0')
from gi.repository import Gdk, GdkPixbuf, GLib, Gtk

HERE = os.path.dirname(os.path.realpath(__file__))
FILE = os.path.join(GLib.get_user_config_dir(), 'pressmatch-overlay', 'placement.json')
# extension.js ile aynı değerler
DEFAULT = {'right': 170, 'bottom': 0, 'scale': 0.8}
WIDTH, HEIGHT, RADIUS, FILLET, PRINT_W, PRINT_H = 168, 160, 38, 22, 132, 131
SNAP = 14  # alt kenara bu kadar yaklaşınca yapışır


def print_surface():
    pb = GdkPixbuf.Pixbuf.new_from_file(os.path.join(HERE, 'print.png'))
    w, h, n = pb.get_width(), pb.get_height(), pb.get_n_channels()
    raw = np.frombuffer(pb.get_pixels(), np.uint8)
    field = np.stack([raw[y * pb.get_rowstride():][:w * n:n] for y in range(h)]) / 255
    alpha = np.clip((field - .43) / .14, 0, 1)
    argb = np.zeros((h, w, 4), np.uint8)
    for i, c in enumerate((1.0, .72, .45)):  # önçarpılmış BGR
        argb[..., i] = alpha * c * 255
    argb[..., 3] = alpha * 255
    data = bytearray(argb.tobytes())
    return cairo.ImageSurface.create_for_data(data, cairo.FORMAT_ARGB32, w, h), data


class Window(Gtk.ApplicationWindow):
    def __init__(self, app):
        super().__init__(application=app, title='PressMatch Overlay Position', decorated=False)
        self.value = dict(DEFAULT)
        try:
            with open(FILE) as f:
                saved = json.load(f)
            self.value.update({k: saved[k] for k in DEFAULT
                               if isinstance(saved.get(k), (int, float))})
        except (OSError, ValueError, AttributeError):
            pass
        self.surface, self._data = print_surface()
        self.area = Gtk.DrawingArea(hexpand=True, vexpand=True, focusable=True)
        self.area.set_draw_func(self.draw)
        self.area.set_cursor(Gdk.Cursor.new_from_name('grab'))
        save = Gtk.Button(label='Save', css_classes=['suggested-action', 'pill'])
        save.connect('clicked', lambda _b: (self.save(), self.close()))
        cancel = Gtk.Button(label='Cancel', css_classes=['pill'])
        cancel.connect('clicked', lambda _b: self.close())
        buttons = Gtk.Box(spacing=12, halign=Gtk.Align.CENTER, valign=Gtk.Align.CENTER,
                          margin_top=60)
        for button in (cancel, save):
            button.set_focusable(False)  # Enter ve oklar hep pencereye gitsin
            button.set_size_request(120, 40)
            buttons.append(button)
        overlay = Gtk.Overlay(child=self.area)
        overlay.add_overlay(buttons)
        self.set_child(overlay)

        drag = Gtk.GestureDrag()
        drag.connect('drag-begin', self.drag_begin)
        drag.connect('drag-update', self.drag_update)
        drag.connect('drag-end', lambda *_: self.area.set_cursor(
            Gdk.Cursor.new_from_name('grab')))
        self.area.add_controller(drag)
        scroll = Gtk.EventControllerScroll(flags=Gtk.EventControllerScrollFlags.VERTICAL)
        scroll.connect('scroll', lambda _c, _x, dy: self.change(scale=-dy * .02) or True)
        self.area.add_controller(scroll)
        keys = Gtk.EventControllerKey()
        keys.connect('key-pressed', self.key)
        self.add_controller(keys)
        Gtk.Settings.get_default().set_property('gtk-application-prefer-dark-theme', True)
        self.fullscreen()

    def size(self):
        s = self.value['scale']
        return WIDTH * s, HEIGHT * s

    def change(self, right=0, bottom=0, scale=0):
        self.put(self.value['right'] + right, self.value['bottom'] + bottom,
                 self.value['scale'] + scale)

    def put(self, right, bottom, scale):
        W, H = self.area.get_width(), self.area.get_height()
        scale = round(min(max(scale, .4), 1.5), 2)
        half = (WIDTH / 2 + FILLET) * scale
        self.value = {
            'right': round(min(max(right, half), W - half)),
            'bottom': round(min(max(bottom, 0), H - HEIGHT * scale)),
            'scale': scale,
        }
        self.area.queue_draw()

    def drag_begin(self, _g, x, y):
        self.area.set_cursor(Gdk.Cursor.new_from_name('grabbing'))
        W, H = self.area.get_width(), self.area.get_height()
        w, h = self.size()
        cx, cy = W - self.value['right'], H - self.value['bottom'] - h / 2
        if abs(x - cx) > w / 2 or abs(y - cy) > h / 2:  # boş yere tıklandı: oraya getir
            cx, cy = x, y
        self.start = cx, cy
        self.drag_update(None, 0, 0)

    def drag_update(self, _g, dx, dy):
        W, H = self.area.get_width(), self.area.get_height()
        bottom = H - (self.start[1] + dy) - self.size()[1] / 2
        self.put(W - (self.start[0] + dx), 0 if bottom < SNAP else bottom,
                 self.value['scale'])

    def key(self, _c, key, _code, state):
        step = 10 if state & Gdk.ModifierType.SHIFT_MASK else 1
        K = Gdk
        if key == K.KEY_Escape:
            self.close()
        elif key in (K.KEY_Return, K.KEY_KP_Enter):
            self.save()
            self.close()
        elif key == K.KEY_Left:
            self.change(right=step)
        elif key == K.KEY_Right:
            self.change(right=-step)
        elif key == K.KEY_Up:
            self.change(bottom=step)
        elif key == K.KEY_Down:
            self.change(bottom=-step)
        elif key in (K.KEY_plus, K.KEY_KP_Add, K.KEY_equal):
            self.change(scale=.02)
        elif key in (K.KEY_minus, K.KEY_KP_Subtract):
            self.change(scale=-.02)
        else:
            return False
        return True

    def save(self):
        os.makedirs(os.path.dirname(FILE), exist_ok=True)
        with open(FILE + '.yeni', 'w') as f:
            json.dump(self.value, f)
        os.replace(FILE + '.yeni', FILE)

    def draw(self, _area, cr, W, H):
        cr.set_source_rgb(.13, .16, .22)
        cr.paint()
        s = self.value['scale']
        w, h = self.size()
        cx, y2 = W - self.value['right'], H - self.value['bottom']
        x1, x2, y1 = cx - w / 2, cx + w / 2, y2 - h
        r, f, pi = RADIUS * s, FILLET * s, math.pi

        cr.set_source_rgba(1, 1, 1, .22)  # orta çizgisi
        cr.set_line_width(1)
        cr.set_dash([4, 5])
        cr.move_to(round(cx) + .5, 0)
        cr.line_to(round(cx) + .5, y1)
        cr.stroke()
        cr.set_dash([])

        if self.value['bottom'] == 0:
            cr.move_to(x1 - f, y2)
            cr.arc_negative(x1 - f, y2 - f, f, pi / 2, 0)
            cr.arc(x1 + r, y1 + r, r, pi, 1.5 * pi)
            cr.arc(x2 - r, y1 + r, r, 1.5 * pi, 2 * pi)
            cr.arc_negative(x2 + f, y2 - f, f, pi, pi / 2)
        else:
            cr.arc(x1 + r, y1 + r, r, pi, 1.5 * pi)
            cr.arc(x2 - r, y1 + r, r, 1.5 * pi, 2 * pi)
            cr.arc(x2 - r, y2 - r, r, 0, .5 * pi)
            cr.arc(x1 + r, y2 - r, r, .5 * pi, pi)
        cr.close_path()
        cr.set_source_rgb(0, 0, 0)
        cr.fill()

        cr.save()
        cr.translate(cx - PRINT_W * s / 2, (y1 + y2) / 2 - PRINT_H * s / 2)
        cr.scale(PRINT_W * s / self.surface.get_width(), PRINT_H * s / self.surface.get_height())
        cr.set_source_surface(self.surface, 0, 0)
        cr.get_source().set_filter(cairo.FILTER_GOOD)
        cr.paint()
        cr.restore()

        edge = 'docked to bottom edge' if self.value['bottom'] == 0 else f"bottom {self.value['bottom']} px"
        lines = [(30, 1, 'Drag the window above your fingerprint sensor'),
                 (18, .9, f"right {self.value['right']} px  ·  {edge}  ·  scale {round(s * 100)}%"),
                 (15, .7, 'Scroll or + / −: resize     Arrows: 1 px, Shift: 10 px'),
                 (15, .7, 'Enter: save     Esc: cancel')]
        y = H * .34
        for size, a, text in lines:
            cr.select_font_face('Adwaita Sans', cairo.FONT_SLANT_NORMAL,
                                cairo.FONT_WEIGHT_BOLD if size == 30 else cairo.FONT_WEIGHT_NORMAL)
            cr.set_font_size(size)
            e = cr.text_extents(text)
            cr.move_to(W / 2 - e.width / 2 - e.x_bearing, y)
            cr.set_source_rgba(1, 1, 1, a)
            cr.show_text(text)
            y += size + 22


app = Gtk.Application(application_id='org.pressmatch.OverlayPosition')
app.connect('activate', lambda a: (a.get_active_window() or Window(a)).present())
sys.exit(app.run())
