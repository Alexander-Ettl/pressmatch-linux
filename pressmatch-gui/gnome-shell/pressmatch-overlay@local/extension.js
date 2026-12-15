// Kilit ekranında ve masaüstünde, parmak izi okuyucusu dinlerken ekranın alt
// kenarından siyah bir pencere çıkarır ve içinde bir parmak izi belirtir.
//
// Yalnızca görüntüdür: kimlik doğrulamaya karışmaz, parmak izi verisi okumaz.
// Çizilen iz yapaydır (iz-uret.py). fprintd'den yalnızca okuyucunun bekleme,
// "parmak değdi" ve "eşleşti / eşleşmedi" haberleri dinlenir.

import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import GdkPixbuf from 'gi://GdkPixbuf';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import St from 'gi://St';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

// Konum ve boyut "Parmak izi konumu" aracıyla ayarlanır (konum-ayarla.py).
// Dosya her açılışta yeniden okunur; oturumu kapatmak gerekmez.
const PLACEMENT_FILE = 'pressmatch-overlay/placement.json';
const DEFAULT_PLACEMENT = {
    right: 170,   // pencerenin ortasından ekranın sağ kenarına
    bottom: 0,    // pencerenin altından ekranın alt kenarına; 0 = kenara bitişik
    scale: 0.8,
};

// Ölçüler mantıksal pikseldir (scale = 1 iken).
const WINDOW_WIDTH = 168;
const WINDOW_HEIGHT = 160;
const CORNER_RADIUS = 38;
const FILLET = 22;             // alt kenarla birleşen içbükey köşe
const PRINT_WIDTH = 132;       // 108 görünür ikon + her yanda 12 px ışıma payı
const PRINT_HEIGHT = 131;

// Çevrenin kararması (0-1)
const SHADE_IDLE = 0.30;
const SHADE_TOUCH = 0.68;
const CONTENT_OPACITY_TOUCH = 80; // 0-255; parola kutusu / iletişim penceresi

const RESULT_TIMEOUT = 1500;      // parmak kalktı ama sonuç gelmedi
const FAILURE_HOLD = 900;
const MATCH_HOLD = 450;           // masaüstünde eşleşme parıltısının bekleme süresi
const STAGE_HOLD = 260;           // kayıt adımında kısa onay parıltısı
const ENROLL_RETRY_HOLD = 650;
const CANCEL_DEBOUNCE = 180;      // yeni deneme başlamadan önce kısa bekleme
const WAIT_LIFT_TIMEOUT = 6000;   // parmak kalkışı beklenirken güvenlik zaman aşımı

const DBUS_NAME = 'org.freedesktop.DBus';
const DBUS_PATH = '/org/freedesktop/DBus';
const DBUS_PROPS = 'org.freedesktop.DBus.Properties';
const FPRINT_NAME = 'net.reactivated.Fprint';
const FPRINT_MANAGER_PATH = '/net/reactivated/Fprint/Manager';
const FPRINT_MANAGER = 'net.reactivated.Fprint.Manager';
const FPRINT_DEVICE = 'net.reactivated.Fprint.Device';

const COLOR_IDLE = [0.46, 0.49, 0.54];
const COLOR_FAILURE = [1.0, 0.33, 0.30];
const COLOR_MATCH = [1.0, 1.0, 1.0];

const SHADER_DECLARATIONS = `
uniform float reveal;
uniform float lit;
uniform float flash;
uniform vec3 idle_color;
uniform vec3 lit_color;
`;

// Doku: r = çizgi alanı, g = merkezden varış süresi, b = ışıma
const SHADER_CODE = `
vec4 t = cogl_color_out;
float drawn = smoothstep(0.0, 1.0, (reveal * 1.45 - t.g) / 0.45);
float wave = smoothstep(0.0, 1.0, (lit * 1.25 - t.g) / 0.25);
float edge = mix(0.98, 0.50, drawn);
float aa = max(fwidth(t.r) * 0.75, 0.045);
float ridge = smoothstep(edge - aa, edge + aa, t.r) * drawn;
float fa = (reveal * 1.45 - t.g - 0.10) / 0.12;
float fb = (lit * 1.25 - t.g - 0.10) / 0.10;
float front = exp(-fa * fa) * (1.0 - smoothstep(0.85, 1.0, reveal)) * 0.55
            + exp(-fb * fb) * smoothstep(0.0, 0.1, lit) * (1.0 - smoothstep(0.85, 1.0, lit));
vec3 ink = mix(idle_color, lit_color, wave);
vec3 rgb = ink * ridge;
rgb += mix(lit_color, vec3(1.0), 0.6) * ridge * front * 0.8;
rgb += lit_color * t.b * (wave * 0.16 + front * 0.12 + flash * 0.22);
rgb = mix(rgb, vec3(1.0), ridge * flash * 0.6);
cogl_color_out = vec4(clamp(rgb, 0.0, 1.0), 1.0) * t.a;
`;

function loadPlacement() {
    const placement = {...DEFAULT_PLACEMENT};
    try {
        const path = GLib.build_filenamev([GLib.get_user_config_dir(), PLACEMENT_FILE]);
        const [, bytes] = GLib.file_get_contents(path);
        const saved = JSON.parse(new TextDecoder().decode(bytes));
        for (const key in placement) {
            if (Number.isFinite(saved[key]))
                placement[key] = saved[key];
        }
    } catch (e) {
        if (!e.matches?.(GLib.FileError, GLib.FileError.NOENT))
            console.warn(`PressMatch Overlay: could not read placement: ${e.message}`);
    }
    placement.scale = Math.min(Math.max(placement.scale, 0.4), 1.5);
    return placement;
}

const floatProp = name => GObject.ParamSpec.float(
    name, null, null, GObject.ParamFlags.READWRITE, 0, 1, 0);

const PrintEffect = GObject.registerClass({
    GTypeName: 'PressMatchPrintEffect',
    Properties: {
        'reveal': floatProp('reveal'),
        'lit': floatProp('lit'),
        'flash': floatProp('flash'),
    },
}, class PrintEffect extends Clutter.ShaderEffect {
    _init(params) {
        this._values = {reveal: 0, lit: 0, flash: 0};
        super._init(params);
        for (const name in this._values)
            this.set_uniform_float(name, 1, [this._values[name]]);
        this.setColor('idle_color', COLOR_IDLE);
        this.setColor('lit_color', COLOR_MATCH);
    }

    vfunc_get_static_snippet() {
        return Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT,
            SHADER_DECLARATIONS, SHADER_CODE);
    }

    setColor(name, rgb) {
        this.set_uniform_float(name, 3, rgb);
        this.queue_repaint();
    }

    _setValue(name, value) {
        if (this._values[name] === value)
            return;
        this._values[name] = value;
        this.set_uniform_float(name, 1, [value]);
        this.queue_repaint();
        this.notify(name);
    }

    get reveal() {
        return this._values.reveal;
    }

    set reveal(v) {
        this._setValue('reveal', v);
    }

    get lit() {
        return this._values.lit;
    }

    set lit(v) {
        this._setValue('lit', v);
    }

    get flash() {
        return this._values.flash;
    }

    set flash(v) {
        this._setValue('flash', v);
    }
});

// Kilit ekranı ve masaüstü için ortak görsel katman (karartma + siyah pencere + iz).
class FingerprintView {
    constructor(path, contentActors) {
        this._path = path;
        this._contentActors = contentActors;
        this._placement = loadPlacement();
        this._state = 'hidden';
        this._progress = 0;
        this._presence = 0;
        this._presenceTarget = 0;
        this._presenceTimeline = null;
        this._rise = 0;
        this._floating = false;

        this.shade = new St.Widget({
            style: 'background-color: #000;',
            reactive: false,
            visible: false,
            opacity: 0,
        });

        this.window = new St.Widget({
            reactive: false,
            visible: false,
            clip_to_allocation: true, // yükselirken alttaki ikinci ekrana taşmasın
        });
        this.window.set_pivot_point(0.5, 0.5);

        this._shape = new St.DrawingArea({reactive: false});
        this._shape.connect('repaint', area => this._drawShape(area));
        this.window.add_child(this._shape);

        this._effect = new PrintEffect();
        this._print = new St.Widget({reactive: false});
        this._print.set_pivot_point(0.5, 0.5);
        this._print.content = this._loadTexture();
        this._print.add_effect_with_name('iz', this._effect);
        this.window.add_child(this._print);

        this._accent = this._accentColor();
        this._effect.setColor('lit_color', this._accent);
    }

    get state() {
        return this._state;
    }

    get presence() {
        return this._presence;
    }

    get presenceTarget() {
        return this._presenceTarget;
    }

    get progress() {
        return this._progress;
    }

    get useMotion() {
        const settings = St.Settings.get();
        return settings.enableAnimations &&
            settings.reducedMotion !== St.ReducedMotion.REDUCE;
    }

    _loadTexture() {
        const pixbuf = GdkPixbuf.Pixbuf.new_from_file(`${this._path}/print.png`)
            .add_alpha(false, 0, 0, 0);
        const content =
            St.ImageContent.new_with_preferred_size(pixbuf.width, pixbuf.height);
        content.set_bytes(
            global.stage.context.get_backend().get_cogl_context(),
            pixbuf.read_pixel_bytes(), Cogl.PixelFormat.RGBA_8888,
            pixbuf.width, pixbuf.height, pixbuf.rowstride);
        return content;
    }

    _accentColor() {
        const [color] = St.ThemeContext.get_for_stage(global.stage).get_accent_color();
        // Siyah üstünde okunması için beyaza doğru aç
        return [color.red, color.green, color.blue].map(c => 0.25 + 0.75 * c / 255);
    }

    reloadPlacement() {
        this._placement = loadPlacement();
        this._accent = this._accentColor();
        this.relayout();
    }

    relayout() {
        const monitor = Main.layoutManager.primaryMonitor;
        if (!monitor || !this.window)
            return;
        const factor = St.ThemeContext.get_for_stage(global.stage).scaleFactor;
        const s = factor * this._placement.scale;
        const width = Math.round((WINDOW_WIDTH + 2 * FILLET) * s);
        const height = Math.round(WINDOW_HEIGHT * s);

        this.shade.set_position(0, 0);
        this.shade.set_size(global.screen_width, global.screen_height);

        // Ayar ne olursa olsun pencere ekranda kalsın
        const clamp = (v, max) => Math.round(Math.min(Math.max(v, 0), max));
        const bottom = clamp(this._placement.bottom * factor, monitor.height - height);
        this._floating = bottom > 0;
        this.window.set_position(
            monitor.x + clamp(monitor.width - this._placement.right * factor - width / 2,
                monitor.width - width),
            monitor.y + monitor.height - height - bottom);
        this.window.set_size(width, height);
        this._shape.set_position(0, 0);
        this._shape.set_size(width, height);
        this._shape.queue_repaint();
        this._print.set_size(PRINT_WIDTH * s, PRINT_HEIGHT * s);
        this._print.set_position(
            Math.round((width - PRINT_WIDTH * s) / 2),
            Math.round((height - PRINT_HEIGHT * s) / 2));
        this.setProgress(this._progress);
    }

    _drawShape(area) {
        const [w, h] = area.get_surface_size();
        const cr = area.get_context();
        const k = w / (WINDOW_WIDTH + 2 * FILLET);
        if (this._floating) {
            const r = CORNER_RADIUS * k, x1 = FILLET * k, x2 = w - x1;
            cr.arc(x1 + r, r, r, Math.PI, 1.5 * Math.PI);
            cr.arc(x2 - r, r, r, 1.5 * Math.PI, 2 * Math.PI);
            cr.arc(x2 - r, h - r, r, 0, 0.5 * Math.PI);
            cr.arc(x1 + r, h - r, r, 0.5 * Math.PI, Math.PI);
            cr.closePath();
            cr.setSourceRGBA(0, 0, 0, 1);
            cr.fill();
            cr.$dispose();
            return;
        }

        // Yükselirken de alt kenarla birleşik kalır; kavisler boyla birlikte büyür
        const top = h * (1 - this._rise);
        const f = Math.min(FILLET * k, (h - top) * 0.35);
        const r = Math.min(CORNER_RADIUS * k, (h - top) * 0.6);
        const left = FILLET * k, right = w - left;
        cr.moveTo(left - f, h);
        cr.arcNegative(left - f, h - f, f, Math.PI / 2, 0);
        cr.arc(left + r, top + r, r, Math.PI, 1.5 * Math.PI);
        cr.arc(right - r, top + r, r, 1.5 * Math.PI, 2 * Math.PI);
        cr.arcNegative(right + f, h - f, f, Math.PI, Math.PI / 2);
        cr.closePath();
        cr.setSourceRGBA(0, 0, 0, 1);
        cr.fill();
        cr.$dispose();
    }

    setProgress(progress) {
        this._progress = progress;
        this.window.visible = progress > 0;
        // Kenara bitişikse alttan yükselir, değilse yerinde büyüyerek belirir
        const rises = this.useMotion && !this._floating;
        const rise = rises ? progress : 1;
        const zoom = this.useMotion && this._floating ? 0.82 + 0.18 * progress : 1;
        this.window.opacity = rises ? 255 : Math.round(255 * progress);
        this.window.set_scale(zoom, zoom);
        this._print.translation_y = (1 - rise) * this.window.height;
        if (this._rise !== rise) {
            this._rise = rise;
            this._shape.queue_repaint();
        }

        if (progress === 0 && this._state !== 'hidden')
            this.setState('hidden');
        else if (progress > 0.6 && this._state === 'hidden')
            this.setState('idle');
    }

    animatePresence(target, actor, onUpdate) {
        if (this._presenceTarget === target)
            return;
        this._presenceTarget = target;
        this._presenceTimeline?.stop();
        this._presenceTimeline = null;

        const start = this._presence;
        const timeline = new Clutter.Timeline({
            actor,
            duration: St.Settings.get().enableAnimations ? (target ? 460 : 240) : 1,
            progress_mode: target
                ? Clutter.AnimationMode.EASE_OUT_QUINT
                : Clutter.AnimationMode.EASE_IN_QUAD,
        });
        timeline.connect('new-frame', () => {
            this._presence = start + (target - start) * timeline.get_progress();
            onUpdate(this._presence);
        });
        timeline.connect('completed', () => {
            this._presence = target;
            this._presenceTimeline = null;
            onUpdate(this._presence);
        });
        this._presenceTimeline = timeline;
        timeline.start();
    }

    resetImmediate() {
        this._presenceTimeline?.stop();
        this._presenceTimeline = null;
        this._presence = 0;
        this._presenceTarget = 0;
        this._progress = 0;
        this._rise = 0;
        this._state = 'hidden';
        if (this._print) {
            this._print.remove_all_transitions();
            this._print.translation_x = 0;
            this._print.translation_y = 0;
            this._print.set_scale(1, 1);
        }
        this._effect.reveal = 0;
        this._effect.lit = 0;
        this._effect.flash = 0;
        this.window.visible = false;
        this.surroundings(0, 255, 0);
    }

    _animate(name, value, duration, mode = Clutter.AnimationMode.EASE_OUT_QUAD) {
        this._print.ease_property(`@effects.iz.${name}`, value, {duration, mode});
    }

    surroundings(shade, contentOpacity, duration) {
        const mode = Clutter.AnimationMode.EASE_OUT_QUAD;
        const targetOpacity = Math.round(255 * shade);
        this.shade.remove_transition('opacity');
        if (targetOpacity > 0)
            this.shade.visible = true;
        if (duration <= 1 || this.shade.opacity === targetOpacity) {
            this.shade.opacity = targetOpacity;
            this.shade.visible = targetOpacity > 0;
        } else {
            this.shade.ease({
                opacity: targetOpacity,
                duration,
                mode,
                onStopped: finished => {
                    if (finished && targetOpacity === 0 && this.shade)
                        this.shade.visible = false;
                },
            });
        }
        for (const actor of this._contentActors) {
            if (!actor)
                continue;
            if (duration <= 1) {
                actor.remove_transition('opacity');
                actor.opacity = contentOpacity;
            } else {
                actor.ease({opacity: contentOpacity, duration, mode});
            }
        }
    }

    _scalePrint(scale, duration, mode = Clutter.AnimationMode.EASE_OUT_CUBIC) {
        if (!this.useMotion)
            scale = 1;
        this._print.ease({scale_x: scale, scale_y: scale, duration, mode});
    }

    markUnlocking() {
        this._state = 'unlocking';
    }

    setState(state) {
        const previous = this._state;
        this._state = state;

        switch (state) {
        case 'hidden':
            this._print.remove_all_transitions();
            this._print.translation_x = 0;
            this._effect.reveal = 0;
            this._effect.lit = 0;
            this._effect.flash = 0;
            this.surroundings(0, 255, 200);
            break;

        case 'idle':
            this.surroundings(SHADE_IDLE, 255, previous === 'hidden' ? 600 : 350);
            this._animate('lit', 0, 350);
            this._animate('flash', 0, 250);
            if (previous === 'hidden') {
                // İz derinden yüzeye çıkarken çekirdekten dışa doğru çizilir
                this._effect.setColor('lit_color', this._accent);
                this._print.set_scale(
                    this.useMotion ? 0.8 : 1, this.useMotion ? 0.8 : 1);
                this._animate('reveal', 1, 1100, Clutter.AnimationMode.EASE_OUT_QUAD);
                this._scalePrint(1, 1100);
            } else {
                this._animate('reveal', 1, 250);
                this._scalePrint(1, 300);
            }
            break;

        case 'touch':
            this._print.remove_transition('translation-x');
            this._print.translation_x = 0;
            this._effect.setColor('lit_color', this._accent);
            this._effect.flash = 0;
            if (previous === 'failure')
                this._effect.lit = 0;
            this.surroundings(SHADE_TOUCH, CONTENT_OPACITY_TOUCH, 180);
            this._animate('reveal', 1, 120);
            this._animate('lit', 1, 280, Clutter.AnimationMode.EASE_OUT_QUAD);
            this._scalePrint(1.07, 280);
            break;

        case 'match':
            this.surroundings(SHADE_TOUCH, CONTENT_OPACITY_TOUCH, 120);
            this._effect.setColor('lit_color', this._accent);
            this._animate('reveal', 1, 100);
            this._animate('lit', 1, 120);
            this._animate('flash', 1, 140);
            this._scalePrint(1.07, 140);
            break;

        case 'stage':
            this.surroundings(SHADE_IDLE, 255, 220);
            this._effect.setColor('lit_color', this._accent);
            this._animate('reveal', 1, 80);
            this._animate('lit', 1, 100);
            this._animate('flash', 0.85, 120);
            this._scalePrint(1.06, 120);
            break;

        case 'failure':
            this._effect.setColor('lit_color', COLOR_FAILURE);
            this._effect.flash = 0;
            this.surroundings(SHADE_IDLE, 255, 300);
            this._animate('reveal', 1, 100);
            this._animate('lit', 1, 120);
            this._scalePrint(1, 250);
            if (this.useMotion)
                this._shake();
            break;
        }
    }

    _shake() {
        const s = St.ThemeContext.get_for_stage(global.stage).scaleFactor;
        this._print.translation_x = -6 * s;
        this._print.ease({
            translation_x: 6 * s,
            duration: 70,
            mode: Clutter.AnimationMode.EASE_IN_OUT_QUAD,
            repeatCount: 3,
            autoReverse: true,
            onStopped: () => this._print?.set({translation_x: 0}),
        });
    }

    destroy(alive) {
        this._presenceTimeline?.stop();
        this._presenceTimeline = null;

        const print = this._print;
        this._print = null;
        if (!alive)
            return;

        for (const actor of this._contentActors) {
            if (!actor)
                continue;
            actor.remove_transition('opacity');
            actor.opacity = 255;
        }
        print?.remove_all_transitions();
        this.shade?.remove_all_transitions();
        this.window?.destroy();
        this.shade?.destroy();
        this.window = null;
        this.shade = null;
    }
}

// Kilit ekranı denetleyicisi: GNOME'un özgün sol-alt göstergesini devralır.
class LockScreenController {
    constructor(dialog, path) {
        this._dialog = dialog;
        this._button = dialog._authIndicatorButton;
        this._buttonHasFingerprint = false;
        this._fprintActive = false;
        this._expectingFingerprint = false;
        this._touched = false;
        this._fingerNeeded = false;
        this._timeoutId = 0;
        this._syncId = 0;
        this._expectTimeoutId = 0;

        this._view = new FingerprintView(path, [dialog._stack, dialog._notificationsBox]);
        const mainBox = this._button.get_parent();
        this._dialog.insert_child_below(this._view.shade, mainBox);
        this._dialog.add_child(this._view.window);

        this._connect();
        this._view.relayout();
        this._sync();
    }

    _connect() {
        this._dialog._adjustment.connectObject('notify::value',
            () => this._updatePosition(), this);
        this._button._iconsBox.connectObject(
            'child-added', () => this._onButtonChanged(true),
            'child-removed', () => this._onButtonChanged(false), this);
        this._dialog._promptBox.connectObject('child-added',
            (_, child) => this._watchPrompt(child), this);
        for (const child of this._dialog._promptBox.get_children())
            this._watchPrompt(child);
        Main.layoutManager.connectObject('monitors-changed',
            () => this._view.relayout(), this);
        St.ThemeContext.get_for_stage(global.stage).connectObject('notify::scale-factor',
            () => this._view.relayout(), this);
    }

    _promptHasFingerprintMechanism(prompt) {
        const mechs = prompt?._userVerifier?._authServices?._enabledMechanisms;
        return Array.isArray(mechs) && mechs.some(m => m.role === 'fingerprint');
    }

    _clearExpectTimeout() {
        if (this._expectTimeoutId)
            GLib.source_remove(this._expectTimeoutId);
        this._expectTimeoutId = 0;
    }

    _watchPrompt(prompt) {
        if (GObject.signal_lookup('verification-complete', prompt.constructor.$gtype))
            prompt.connectObject('verification-complete', () => this._unlocking(), this);
        if (GObject.signal_lookup('mechanisms-changed', prompt.constructor.$gtype)) {
            prompt.connectObject('mechanisms-changed', () => {
                if (this._expectingFingerprint && !this._promptHasFingerprintMechanism(prompt)) {
                    this._expectingFingerprint = false;
                    this._clearExpectTimeout();
                    this._syncPresence();
                }
            }, this);
        }
        prompt.connectObject('destroy', () => {
            this._expectingFingerprint = false;
            this._clearExpectTimeout();
            this._syncPresence();
        }, this);

        // GNOME, sol-alt parmak izi göstergesini 500 ms gecikmeyle (FINGERPRINT_READY_TIMEOUT_MS)
        // ekler. Parmak izi mekanizması etkinse şifre kutusuyla aynı anda yükselmeye başla.
        if (this._promptHasFingerprintMechanism(prompt)) {
            this._expectingFingerprint = true;
            this._clearExpectTimeout();
            this._expectTimeoutId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 1500, () => {
                this._expectTimeoutId = 0;
                this._expectingFingerprint = false;
                this._syncPresence();
                return GLib.SOURCE_REMOVE;
            });
            this._syncPresence();
        }
    }

    get _listening() {
        return this._fprintActive || this._buttonHasFingerprint || this._expectingFingerprint;
    }

    get _open() {
        return this._dialog._adjustment.value > 0.5 && this._listening;
    }

    _updatePosition() {
        this._view.setProgress(this._dialog._adjustment.value * this._view.presence);
    }

    _onButtonChanged(added) {
        const items = this._button.getItems();
        // Özgün simge ve yazı yalnızca başka bir yöntem de varsa görünür; hiç bekletmeden gizle.
        this._showOriginal(items.some(i => i.role !== 'fingerprint'));
        if (added && items.some(i => i.role === 'fingerprint')) {
            if (this._syncId) {
                GLib.source_remove(this._syncId);
                this._syncId = 0;
            }
            this._buttonHasFingerprint = true;
            this._expectingFingerprint = false;
            this._clearExpectTimeout();
            this._syncPresence();
            return;
        }
        this._queueSync();
    }

    _queueSync() {
        // Kabuk listeyi boşaltıp yeniden doldururken titremesin
        if (this._syncId)
            return;
        this._syncId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 60, () => {
            this._syncId = 0;
            this._sync();
            return GLib.SOURCE_REMOVE;
        });
    }

    _sync() {
        const items = this._button.getItems();
        this._buttonHasFingerprint = items.some(i => i.role === 'fingerprint');
        if (this._buttonHasFingerprint) {
            this._expectingFingerprint = false;
            this._clearExpectTimeout();
        }

        // Özgün simge ve yazı yalnızca başka bir yöntem de varsa görünür.
        // Liste boşken de gizli kalır; yoksa dolarken bir an görünüp kaybolur.
        this._showOriginal(items.some(i => i.role !== 'fingerprint'));
        this._syncPresence();
    }

    _syncPresence() {
        if (this._view.state === 'unlocking')
            return;
        this._view.animatePresence(this._listening ? 1 : 0, this._dialog,
            () => this._updatePosition());
    }

    _showOriginal(show) {
        this._button._iconsBox.opacity = show ? 255 : 0;
        this._button._descriptionLabel.opacity = show ? 255 : 0;
    }

    _after(ms, callback) {
        this._clearTimeout();
        this._timeoutId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
            this._timeoutId = 0;
            callback();
            return GLib.SOURCE_REMOVE;
        });
    }

    _clearTimeout() {
        if (this._timeoutId)
            GLib.source_remove(this._timeoutId);
        this._timeoutId = 0;
    }

    onVerifyFingerSelected() {
        this._fprintActive = true;
        this._expectingFingerprint = false;
        this._clearExpectTimeout();
        this._syncPresence();
    }

    onPropertiesChanged(changed) {
        if ('finger-needed' in changed) {
            const needed = Boolean(changed['finger-needed']);
            this._fingerNeeded = needed;
            if (needed) {
                this._fprintActive = true;
                this._expectingFingerprint = false;
                this._clearExpectTimeout();
                this._syncPresence();
            } else if (!changed['finger-present'] && !this._touched &&
                (this._view.state === 'idle' || this._view.state === 'hidden')) {
                this._fprintActive = false;
                this._queueSync();
            }
        }
        if ('finger-present' in changed)
            this._onFinger(Boolean(changed['finger-present']));
    }

    _onFinger(present) {
        if (!this._open)
            return;
        if (present) {
            this._touched = true;
            if (this._view.state !== 'match' && this._view.state !== 'unlocking') {
                this._clearTimeout();
                this._view.setState('touch');
            }
        } else if (this._view.state === 'touch') {
            this._after(RESULT_TIMEOUT, () => {
                this._touched = false;
                this._view.setState('idle');
            });
        }
    }

    onVerifyStatus(result, done) {
        if (!this._open || this._view.state === 'unlocking')
            return;
        const wasTouched = this._touched || this._view.state === 'touch';
        this._touched = false;
        if (result === 'verify-match') {
            this._view.setState('match');
            // Kilit yine de açılmadıysa (ör. başka bir adım gerekiyorsa) geri dön
            this._after(2500, () => {
                this._view.setState('idle');
                if (!this._fingerNeeded) {
                    this._fprintActive = false;
                    this._syncPresence();
                }
            });
        } else if (result === 'verify-no-match') {
            // Dokunmadan VerifyStop geldiyse iptaldir; kırmızı sallanmasın
            if (!wasTouched && done && !this._fingerNeeded) {
                this._fprintActive = false;
                this._syncPresence();
                return;
            }
            this._view.setState('failure');
            this._after(FAILURE_HOLD, () => {
                this._view.setState('idle');
                if (done && !this._fingerNeeded) {
                    this._fprintActive = false;
                    this._syncPresence();
                }
            });
        } else if (this._view.state === 'touch') {
            // Eksik ya da kısa dokunuş
            this._clearTimeout();
            this._view.setState('idle');
        }
    }

    _unlocking() {
        if (this._view.state === 'match') {
            this._clearTimeout();
            this._view.markUnlocking();
        } else if (this._view.state !== 'hidden') {
            // Parolayla açıldı: pencere sessizce geri çekilir
            this._clearTimeout();
            this._view.setState('idle');
            this._view.markUnlocking();
            this._view.animatePresence(0, this._dialog, () => this._updatePosition());
        }
    }

    _detach() {
        this._clearTimeout();
        this._clearExpectTimeout();
        if (this._syncId)
            GLib.source_remove(this._syncId);
        this._syncId = 0;
        Main.layoutManager.disconnectObject(this);
        St.ThemeContext.get_for_stage(global.stage).disconnectObject(this);
    }

    // Kilit açılıyor: kilit ekranı yukarı kayarken son görüntü yerinde kalsın.
    // Geri kalanı, kabuk kilit ekranını yok edince temizlenir.
    leave() {
        this._detach();
        this._button._iconsBox.disconnectObject(this);
        this._showOriginal(false);
    }

    // dialogAlive: kilit ekranı hâlâ duruyorsa özgün görünüm geri verilir
    destroy(dialogAlive) {
        this._detach();
        if (dialogAlive) {
            this._dialog._adjustment.disconnectObject(this);
            this._button._iconsBox.disconnectObject(this);
            this._dialog._promptBox.disconnectObject(this);
            for (const child of this._dialog._promptBox.get_children())
                child.disconnectObject(this);
            this._showOriginal(true);
        }
        this._view.destroy(dialogAlive);
    }
}

// Masaüstü denetleyicisi: polkit, sudo, fprintd-verify, kayıt vb. her yerde
// fprintd parmak beklediğinde pencereyi gösterir.
class DesktopController {
    constructor(path) {
        this._suspended = false;
        this._fingerNeeded = false;
        this._fingerPresent = false;
        this._touched = false;
        this._enrolling = false;
        this._retracting = false;
        this._timeoutId = 0;
        this._hideTimerId = 0;
        this._waitLiftTimerId = 0;

        this._modalGroup = Main.layoutManager.modalDialogGroup;
        this._view = new FingerprintView(path, [this._modalGroup]);

        if (this._modalGroup && this._modalGroup.get_parent() === Main.uiGroup) {
            Main.uiGroup.insert_child_below(this._view.shade, this._modalGroup);
            Main.uiGroup.insert_child_above(this._view.window, this._modalGroup);
        } else {
            Main.uiGroup.add_child(this._view.shade);
            Main.uiGroup.add_child(this._view.window);
        }

        Main.layoutManager.connectObject('monitors-changed',
            () => this._view.relayout(), this);
        St.ThemeContext.get_for_stage(global.stage).connectObject('notify::scale-factor',
            () => this._view.relayout(), this);
        this._view.relayout();
    }

    get _visibleOrRising() {
        return this._view.presenceTarget === 1 || this._view.progress > 0;
    }

    _ensureLayering() {
        if (this._modalGroup && this._modalGroup.get_parent() === Main.uiGroup) {
            Main.uiGroup.set_child_below_sibling(this._view.shade, this._modalGroup);
            Main.uiGroup.set_child_above_sibling(this._view.window, this._modalGroup);
        }
    }

    _after(ms, callback) {
        this._clearTimeout();
        this._timeoutId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
            this._timeoutId = 0;
            callback();
            return GLib.SOURCE_REMOVE;
        });
    }

    _clearTimeout() {
        if (this._timeoutId)
            GLib.source_remove(this._timeoutId);
        this._timeoutId = 0;
    }

    _scheduleHide(ms) {
        this._clearHideTimer();
        this._hideTimerId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
            this._hideTimerId = 0;
            if (!this._fingerNeeded && !this._fingerPresent && !this._enrolling)
                this._retract();
            return GLib.SOURCE_REMOVE;
        });
    }

    _clearHideTimer() {
        if (this._hideTimerId)
            GLib.source_remove(this._hideTimerId);
        this._hideTimerId = 0;
    }

    _scheduleWaitLift() {
        this._clearWaitLiftTimer();
        this._waitLiftTimerId = GLib.timeout_add(GLib.PRIORITY_DEFAULT, WAIT_LIFT_TIMEOUT, () => {
            this._waitLiftTimerId = 0;
            this._enrolling = false;
            if (!this._fingerNeeded && !this._fingerPresent)
                this._retract();
            return GLib.SOURCE_REMOVE;
        });
    }

    _clearWaitLiftTimer() {
        if (this._waitLiftTimerId)
            GLib.source_remove(this._waitLiftTimerId);
        this._waitLiftTimerId = 0;
    }

    _clearAllTimers() {
        this._clearTimeout();
        this._clearHideTimer();
        this._clearWaitLiftTimer();
    }

    _show() {
        this._clearHideTimer();
        this._clearWaitLiftTimer();
        const wasRetracting = this._retracting;
        this._retracting = false;
        if (this._view.presenceTarget !== 1) {
            this._ensureLayering();
            this._view.reloadPlacement();
            if (wasRetracting && this._view.state !== 'hidden')
                this._view.setState('idle');
            this._view.animatePresence(1, Main.uiGroup,
                p => this._view.setProgress(p));
        }
    }

    _retract() {
        this._clearAllTimers();
        this._enrolling = false;
        this._touched = false;
        if (this._view.presence === 0 && this._view.presenceTarget === 0)
            return;
        this._retracting = true;
        // Pencere geri çekilirken çevre de eşzamanlı aydınlansın
        this._view.surroundings(0, 255, St.Settings.get().enableAnimations ? 240 : 1);
        this._view.animatePresence(0, Main.uiGroup, p => {
            this._view.setProgress(p);
            if (p === 0)
                this._retracting = false;
        });
    }

    _finishHold() {
        if (this._fingerNeeded || this._enrolling) {
            this._view.setState('idle');
            if (!this._fingerNeeded)
                this._scheduleWaitLift();
        } else {
            this._retract();
        }
    }

    onVerifyFingerSelected() {
        if (this._suspended)
            return;
        // Arka plan karesi beklenirken pencere hemen yükselmeye başlasın
        this._show();
        if (!this._fingerNeeded && !this._fingerPresent)
            this._scheduleHide(2500);
    }

    onPropertiesChanged(changed) {
        if (this._suspended)
            return;

        if ('finger-needed' in changed) {
            const needed = Boolean(changed['finger-needed']);
            this._fingerNeeded = needed;
            if (needed) {
                this._show();
            } else if (!changed['finger-present']) {
                // Dokunma sonrası finger-needed hemen düşer; touch / sonuç durumlarında
                // sonucu bekleriz. Hiç dokunulmadıysa istemci oturumu durdurmuştur.
                const st = this._view.state;
                if ((st === 'idle' || st === 'hidden') && !this._touched && !this._enrolling) {
                    this._scheduleHide(CANCEL_DEBOUNCE);
                } else if (st === 'idle' && !this._touched && this._enrolling) {
                    // Kayıt sırasında dokunmadan EnrollStop çağrıldı
                    this._enrolling = false;
                    this._scheduleHide(CANCEL_DEBOUNCE);
                }
            }
        }

        if ('finger-present' in changed) {
            const present = Boolean(changed['finger-present']);
            this._fingerPresent = present;
            if (present) {
                this._touched = true;
                this._clearTimeout();
                this._show();
                if (this._view.state !== 'match')
                    this._view.setState('touch');
            } else if (this._view.state === 'touch') {
                this._after(RESULT_TIMEOUT, () => {
                    this._touched = false;
                    this._finishHold();
                });
            }
        }
    }

    onVerifyStatus(result, done) {
        if (this._suspended || !this._visibleOrRising)
            return;
        this._enrolling = false;
        this._clearHideTimer();
        this._clearWaitLiftTimer();

        const wasTouched = this._touched || this._view.state === 'touch';
        this._touched = false;

        if (result === 'verify-match') {
            this._view.setState('match');
            this._after(MATCH_HOLD, () => this._finishHold());
        } else if (result === 'verify-no-match') {
            // Dokunmadan VerifyStop / Ctrl+C geldiğinde fprintd verify-no-match(done=true) yollar
            if (!wasTouched && done && !this._fingerNeeded) {
                this._retract();
                return;
            }
            this._view.setState('failure');
            this._after(FAILURE_HOLD, () => this._finishHold());
        } else if (done) {
            if (wasTouched) {
                this._view.setState('failure');
                this._after(FAILURE_HOLD, () => this._finishHold());
            } else {
                this._retract();
            }
        } else {
            // Eksik ya da ortalanmamış dokunuş (done=false): açık kal, yeniden dene
            this._clearTimeout();
            this._view.setState('idle');
            if (!this._fingerNeeded)
                this._scheduleWaitLift();
        }
    }

    onEnrollStatus(result, done) {
        if (this._suspended || !this._visibleOrRising)
            return;
        this._clearHideTimer();
        this._clearWaitLiftTimer();

        const wasTouched = this._touched || this._view.state === 'touch';
        this._touched = false;

        if (result === 'enroll-completed') {
            this._enrolling = false;
            this._view.setState('match');
            this._after(MATCH_HOLD, () => this._finishHold());
        } else if (result === 'enroll-stage-passed') {
            this._enrolling = !done;
            this._view.setState('stage');
            this._after(STAGE_HOLD, () => this._finishHold());
        } else if (done) {
            this._enrolling = false;
            if (wasTouched) {
                this._view.setState('failure');
                this._after(FAILURE_HOLD, () => this._finishHold());
            } else {
                this._retract();
            }
        } else {
            this._enrolling = true;
            this._view.setState('failure');
            this._after(ENROLL_RETRY_HOLD, () => this._finishHold());
        }
    }

    onServiceLost() {
        this._fingerNeeded = false;
        this._fingerPresent = false;
        this._touched = false;
        this._enrolling = false;
        if (!this._suspended)
            this._retract();
    }

    suspend() {
        if (this._suspended)
            return;
        this._suspended = true;
        this._clearAllTimers();
        this._fingerNeeded = false;
        this._fingerPresent = false;
        this._touched = false;
        this._enrolling = false;
        this._retracting = false;
        this._view.resetImmediate();
    }

    resume() {
        if (!this._suspended)
            return;
        this._suspended = false;
        this._fingerNeeded = false;
        this._fingerPresent = false;
        this._touched = false;
        this._enrolling = false;
        this._retracting = false;
    }

    destroy() {
        this._clearAllTimers();
        Main.layoutManager.disconnectObject(this);
        St.ThemeContext.get_for_stage(global.stage).disconnectObject(this);
        this._view.destroy(true);
    }
}

export default class FingerprintWindowExtension extends Extension {
    enable() {
        this._enabled = true;
        this._cancellable = new Gio.Cancellable();
        this._bus = Gio.DBus.system;
        this._lockDialog = null;
        this._lockController = null;
        this._desktop = new DesktopController(this.path);

        this._signalIds = [
            this._bus.signal_subscribe(FPRINT_NAME,
                DBUS_PROPS, 'PropertiesChanged',
                null, FPRINT_DEVICE, Gio.DBusSignalFlags.NONE,
                (_c, _s, _p, _i, _n, params) => {
                    const [, changed] = params.recursiveUnpack();
                    this._onPropertiesChanged(changed);
                }),
            this._bus.signal_subscribe(FPRINT_NAME, FPRINT_DEVICE, 'VerifyFingerSelected',
                null, null, Gio.DBusSignalFlags.NONE,
                () => this._onVerifyFingerSelected()),
            this._bus.signal_subscribe(FPRINT_NAME, FPRINT_DEVICE, 'VerifyStatus',
                null, null, Gio.DBusSignalFlags.NONE,
                (_c, _s, _p, _i, _n, params) => {
                    const [result, done] = params.recursiveUnpack();
                    this._onVerifyStatus(result, Boolean(done));
                }),
            this._bus.signal_subscribe(FPRINT_NAME, FPRINT_DEVICE, 'EnrollStatus',
                null, null, Gio.DBusSignalFlags.NONE,
                (_c, _s, _p, _i, _n, params) => {
                    const [result, done] = params.recursiveUnpack();
                    this._onEnrollStatus(result, Boolean(done));
                }),
            this._bus.signal_subscribe(DBUS_NAME, DBUS_NAME, 'NameOwnerChanged',
                DBUS_PATH, FPRINT_NAME, Gio.DBusSignalFlags.NONE,
                (_c, _s, _p, _i, _n, params) => {
                    const [, , newOwner] = params.recursiveUnpack();
                    if (!newOwner)
                        this._desktop?.onServiceLost();
                }),
        ];

        Main.sessionMode.connectObject('updated', () => this._syncMode(), this);
        Main.screenShield?.connectObject(
            'locked-changed', () => this._syncMode(),
            'active-changed', () => this._syncMode(), this);

        this._syncMode();
        if (Main.sessionMode.currentMode !== 'unlock-dialog')
            this._syncInitialFprintState();
    }

    _onVerifyFingerSelected() {
        if (this._lockController)
            this._lockController.onVerifyFingerSelected();
        else
            this._desktop?.onVerifyFingerSelected();
    }

    _onPropertiesChanged(changed) {
        if (this._lockController)
            this._lockController.onPropertiesChanged(changed);
        else
            this._desktop?.onPropertiesChanged(changed);
    }

    _onVerifyStatus(result, done) {
        if (this._lockController)
            this._lockController.onVerifyStatus(result, done);
        else
            this._desktop?.onVerifyStatus(result, done);
    }

    _onEnrollStatus(result, done) {
        if (!this._lockController)
            this._desktop?.onEnrollStatus(result, done);
    }

    _syncMode() {
        if (Main.sessionMode.currentMode === 'unlock-dialog') {
            this._desktop?.suspend();
            this._attachLockDialog();
            return;
        }

        if (this._lockController) {
            this._lockController.leave();
            this._lockController = null;
        }
        // Kilit ekranı yukarı kayıp yok olana kadar masaüstü bekler
        if (!this._lockDialog)
            this._desktop?.resume();
    }

    _attachLockDialog() {
        const dialog = Main.screenShield?._dialog;
        if (!dialog || dialog === this._lockDialog)
            return;
        // Kabuk güncellenip iç yapısı değişirse özgün gösterge olduğu gibi kalır
        if (!dialog._authIndicatorButton?._iconsBox || !dialog._adjustment ||
            !dialog._promptBox || !dialog._stack || !dialog._notificationsBox)
            return;

        this._lockDialog?.disconnectObject(this);
        this._lockController?.destroy(false);

        const controller = new LockScreenController(dialog, this.path);
        this._lockDialog = dialog;
        this._lockController = controller;
        dialog.connectObject('destroy', () => {
            controller.destroy(false);
            if (this._lockController === controller)
                this._lockController = null;
            if (this._lockDialog === dialog)
                this._lockDialog = null;
            if (this._enabled && Main.sessionMode.currentMode !== 'unlock-dialog')
                this._desktop?.resume();
        }, this);
    }

    // fprintd zaten çalışıyorsa (uyandırmadan) mevcut bekleme durumunu okur.
    _syncInitialFprintState() {
        this._bus.call(DBUS_NAME, DBUS_PATH, DBUS_NAME, 'NameHasOwner',
            new GLib.Variant('(s)', [FPRINT_NAME]),
            new GLib.VariantType('(b)'),
            Gio.DBusCallFlags.NONE, 2000, this._cancellable,
            (conn, res) => {
                try {
                    const [hasOwner] = conn.call_finish(res).recursiveUnpack();
                    if (!hasOwner || !this._enabled || this._lockDialog)
                        return;
                    this._queryDefaultDeviceState();
                } catch {
                    // İptal edildi ya da erişilemedi
                }
            });
    }

    _queryDefaultDeviceState() {
        this._bus.call(FPRINT_NAME, FPRINT_MANAGER_PATH, FPRINT_MANAGER, 'GetDefaultDevice',
            null, new GLib.VariantType('(o)'),
            Gio.DBusCallFlags.NONE, 2000, this._cancellable,
            (conn, res) => {
                try {
                    const [devPath] = conn.call_finish(res).recursiveUnpack();
                    if (!devPath || !this._enabled || this._lockDialog)
                        return;
                    this._bus.call(FPRINT_NAME, devPath, DBUS_PROPS, 'GetAll',
                        new GLib.Variant('(s)', [FPRINT_DEVICE]),
                        new GLib.VariantType('(a{sv})'),
                        Gio.DBusCallFlags.NONE, 2000, this._cancellable,
                        (c2, r2) => {
                            try {
                                const [props] = c2.call_finish(r2).recursiveUnpack();
                                if (!this._enabled || this._lockDialog)
                                    return;
                                if (props['finger-needed'] || props['finger-present']) {
                                    this._desktop?.onPropertiesChanged({
                                        'finger-needed': Boolean(props['finger-needed']),
                                        'finger-present': Boolean(props['finger-present']),
                                    });
                                }
                            } catch {
                                // Yoksay
                            }
                        });
                } catch {
                    // Yoksay
                }
            });
    }

    disable() {
        this._enabled = false;
        this._cancellable?.cancel();
        this._cancellable = null;

        Main.sessionMode.disconnectObject(this);
        Main.screenShield?.disconnectObject(this);
        for (const id of this._signalIds ?? [])
            this._bus.signal_unsubscribe(id);
        this._signalIds = [];

        this._desktop?.destroy();
        this._desktop = null;

        if (this._lockController) {
            if (Main.sessionMode.currentMode === 'unlock-dialog') {
                this._lockDialog?.disconnectObject(this);
                this._lockController.destroy(true);
            } else {
                this._lockController.leave();
            }
            this._lockController = null;
        } else {
            this._lockDialog?.disconnectObject(this);
        }
        this._lockDialog = null;
    }
}
