#!/usr/bin/env python3
"""iz.svg ikonundan shader uyumlu, alt-piksel hassasiyetli SDF parmak izi dokusu (iz.png) üretir.
Kanallar: R = işaretli uzaklık alanı (0.5 = çizgi sınırı), G = merkezden varış
süresi, B = ışıma."""
import heapq
import os
import sys

import cairo
import gi
import numpy as np
from PIL import Image, ImageFilter

gi.require_version('Rsvg', '2.0')
from gi.repository import Rsvg

HERE = os.path.dirname(os.path.realpath(__file__))
SVG_PATH = os.path.join(HERE, 'print.svg')
OUT_PATH = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, 'print.png')

# 8x süper örneklemeli kesin SDF hesabı -> 4x pürüzsüz nihai doku (528x524)
# Görünür ikon 108x107, her yanda 12 px ışıma payı -> 132x131 mantıksal piksel.
HI = 8
OUT_SCALE = 4
HI_ICON_W, HI_ICON_H = 108 * HI, 107 * HI
HI_PAD = 12 * HI
HI_W, HI_H = HI_ICON_W + 2 * HI_PAD, HI_ICON_H + 2 * HI_PAD
OUT_W, OUT_H = 132 * OUT_SCALE, 131 * OUT_SCALE


def edt_1d(f):
    """Felzenszwalb-Huttenlocher 1D kesin Öklid uzaklık dönüşümü (karesi)."""
    n = f.shape[0]
    v = np.zeros(n, dtype=np.int32)
    z = np.empty(n + 1, dtype=np.float64)
    k = 0
    v[0] = 0
    z[0] = -np.inf
    z[1] = np.inf
    for q in range(1, n):
        while True:
            r = v[k]
            s = ((f[q] + q * q) - (f[r] + r * r)) / (2.0 * (q - r))
            if s <= z[k]:
                k -= 1
            else:
                break
        k += 1
        v[k] = q
        z[k] = s
        z[k + 1] = np.inf
    out = np.empty(n, dtype=np.float64)
    k = 0
    for q in range(n):
        while z[k + 1] < q:
            k += 1
        d = q - v[k]
        out[q] = d * d + f[v[k]]
    return out


def edt_2d(binary_obstacles):
    """True olan piksellere olan kesin Öklid uzaklığını döner."""
    inf = 1e12
    g = np.where(binary_obstacles, 0.0, inf)
    tmp = np.empty_like(g)
    for x in range(g.shape[1]):
        tmp[:, x] = edt_1d(g[:, x])
    out = np.empty_like(g)
    for y in range(g.shape[0]):
        out[y, :] = edt_1d(tmp[y, :])
    return np.sqrt(out)


def render_svg(w, h, pad, iw, ih):
    handle = Rsvg.Handle.new_from_file(SVG_PATH)
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h)
    cr = cairo.Context(surf)
    vp = Rsvg.Rectangle()
    vp.x = pad
    vp.y = pad
    vp.width = iw
    vp.height = ih
    handle.render_document(cr, vp)
    buf = np.frombuffer(surf.get_data(), dtype=np.uint8).reshape((h, w, 4))
    return buf[:, :, 3].astype(np.float32) / 255.0


def main():
    # 1. 8x çözünürlükte kesin SDF -> merdiven hatası < 0.06 doku pikseli
    alpha_hi = render_svg(HI_W, HI_H, HI_PAD, HI_ICON_W, HI_ICON_H)
    inside_hi = alpha_hi >= 0.5
    dist_in = edt_2d(~inside_hi)
    dist_out = edt_2d(inside_hi)
    sdf_hi = np.where(inside_hi, dist_in - 0.5, -(dist_out - 0.5))

    half_stroke = max(float(np.percentile(dist_in[inside_hi], 92)), 6.0)
    field_hi = np.clip(0.5 + 0.5 * (sdf_hi / half_stroke), 0.0, 1.0)
    # 2x2 ortalama ile 4x nihai boyuta indir (kenarlar pürüzsüz, 0.50 sınırı tam korunur)
    field = field_hi.reshape(OUT_H, 2, OUT_W, 2).mean(axis=(1, 3)).astype(np.float32)

    # 2. G kanalı: 2x kaba ızgarada Dijkstra varış süresi -> 4x'e yumuşak büyütme
    g_scale = 2
    gw, gh = 132 * g_scale, 131 * g_scale
    alpha_g = render_svg(gw, gh, 12 * g_scale, 108 * g_scale, 107 * g_scale)
    inside_g = alpha_g >= 0.5
    cost = np.where(inside_g, 1.0, 2.0).astype(np.float32)
    dist = np.full((gh, gw), np.inf, dtype=np.float64)
    cy, cx = int(gh * 0.53), int(gw * 0.50)
    dist[cy, cx] = 0.0
    q = [(0.0, cy, cx)]
    nb = [(-1, 0, 1.0), (1, 0, 1.0), (0, -1, 1.0), (0, 1, 1.0),
          (-1, -1, 1.4142), (-1, 1, 1.4142), (1, -1, 1.4142), (1, 1, 1.4142)]
    while q:
        d, a, b = heapq.heappop(q)
        if d > dist[a, b]:
            continue
        ca = cost[a, b]
        for da, db, length in nb:
            na, nb_ = a + da, b + db
            if 0 <= na < gh and 0 <= nb_ < gw:
                nd = d + length * 0.5 * (ca + cost[na, nb_])
                if nd < dist[na, nb_]:
                    dist[na, nb_] = nd
                    heapq.heappush(q, (nd, na, nb_))

    max_d = float(np.percentile(dist[inside_g], 99.5))
    arrival_g = np.clip(dist / max_d, 0.0, 1.0)
    arrival_img = Image.fromarray(np.round(arrival_g * 255).astype(np.uint8), mode='L')
    arrival_img = arrival_img.filter(ImageFilter.GaussianBlur(radius=2.0)).resize(
        (OUT_W, OUT_H), Image.Resampling.BILINEAR)
    arrival = np.asarray(arrival_img, dtype=np.float32) / 255.0

    # 3. B kanalı: yumuşak ışıma
    alpha_out = alpha_hi.reshape(OUT_H, 2, OUT_W, 2).mean(axis=(1, 3))
    ink_img = Image.fromarray(np.round(alpha_out * 255).astype(np.uint8), mode='L')
    glow_arr = np.asarray(ink_img.filter(ImageFilter.GaussianBlur(radius=14)), dtype=np.float32)
    if glow_arr.max() > 0:
        glow_arr /= glow_arr.max()

    rgb = np.stack([field, arrival, glow_arr], axis=-1)
    Image.fromarray(np.round(np.clip(rgb, 0.0, 1.0) * 255).astype(np.uint8), mode='RGB').save(OUT_PATH)
    print(f'Saved {OUT_PATH} ({OUT_W}x{OUT_H}, hi_half_stroke={half_stroke:.2f}px)')


if __name__ == '__main__':
    main()
