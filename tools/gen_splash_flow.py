#!/usr/bin/env python3
"""Writes pictures/hailstone_flow.tex and pictures/hailstone_masks.tex: the shipped splash's
animation data, derived from pictures/hailstone.jpg itself (shaders/splash.frag, app/splash_layer.h).

The login splash is a cinemagraph: nothing is drawn over the painting; its own pixels move. The two
textures (PNG bytes under a .tex name, so ui/screen_pictures' folder listing never mistakes them for
pictures to show) tell the shader how:

  hailstone_flow.tex   R,G: the flow vector at each pixel, in UV per flow cycle, encoded around exact
                       zero at 128/255 with kFlowScale = 0.04 (splash.frag decodes it the same way).
                       Waterfalls follow their curved chutes, clouds drift right above the skyline,
                       and chimney smoke rises to the north-east. Where the painting has hard edges
                       (mountains, moons, castle stonework, title) the flow is exact zero (128, 128).
                       B: the water mask (0..1), gated to real water pixels with splitting rocks masked out.
                       A: the chimney smoke mask (0..1).
  hailstone_masks.tex  R: the lit windows, grand portals, lower-right torches and chimney embers.
                       G: multi-radius warm glow around those lights (boosted in the torch grotto).
                       B: plunge-pool mist zones at the waterfalls' feet.
                       A: Voronoi-propagated per-cluster phase and type (0 none, 0.06..0.54 calm
                          windows/halls, 0.62..0.98 lively torches and chimney embers).

Needs Pillow and NumPy.

usage: tools/gen_splash_flow.py [pictures/hailstone.jpg]
"""
from collections import deque
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

FLOW_SCALE = 0.04  # kFlowScale in shaders/splash.frag

path = Path(sys.argv[1] if len(sys.argv) > 1 else "pictures/hailstone.jpg")
img = Image.open(path).convert("RGB")
W, H = img.size
ASPECT = W / float(H)
src = np.asarray(img, dtype=np.float32) / 255.0
yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
xn = (xx + 0.5) / float(W)
yn = (yy + 0.5) / float(H)


def smoothstep(edge0, edge1, x):
    t = np.clip((x - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def gaussian_blur(arr, sigma):
    if sigma <= 0.0:
        return arr.astype(np.float32, copy=True)
    radius = max(1, int(math.ceil(3.5 * sigma)))
    x = np.arange(-radius, radius + 1, dtype=np.float32)
    k = np.exp(-0.5 * (x / sigma) ** 2)
    k /= k.sum()
    pad_x = np.pad(arr.astype(np.float32), ((0, 0), (radius, radius)), mode="edge")
    tmp = np.zeros_like(arr, dtype=np.float32)
    for i, w in enumerate(k):
        tmp += w * pad_x[:, i : i + W]
    pad_y = np.pad(tmp, ((radius, radius), (0, 0)), mode="edge")
    out = np.zeros_like(arr, dtype=np.float32)
    for i, w in enumerate(k):
        out += w * pad_y[i : i + H, :]
    return out


def poly_mask(pts, feather=4.0):
    m = Image.new("L", (W, H), 0)
    ImageDraw.Draw(m).polygon([(x * W, y * H) for x, y in pts], fill=255)
    a = np.asarray(m, dtype=np.float32) / 255.0
    return gaussian_blur(a, feather) if feather > 0.0 else a


def ellipse_mask(cx, cy, rx, ry, feather=6.0):
    m = Image.new("L", (W, H), 0)
    ImageDraw.Draw(m).ellipse([(cx - rx) * W, (cy - ry) * H, (cx + rx) * W, (cy + ry) * H], fill=255)
    a = np.asarray(m, dtype=np.float32) / 255.0
    return gaussian_blur(a, feather) if feather > 0.0 else a


def halfspace_clip(x0, y0, x1, y1, keep_right=True, feather_px=3.0):
    """Smooth mask keeping one side of the directed line (x0,y0)->(x1,y1)."""
    dx, dy = (x1 - x0) * W, (y1 - y0) * H
    n = math.hypot(dx, dy) or 1.0
    # Signed distance in pixels; positive on left of (x0->x1) in screen space (y down):
    # cross = dx*(y-y0) - dy*(x-x0) -> positive is right-hand side in screen space (y down).
    cross = (dx * (yy - y0 * H) - dy * (xx - x0 * W)) / n
    signed = cross if keep_right else -cross
    return smoothstep(-feather_px, feather_px, signed)


def polyline_ribbon(pts, half_widths, speed, feather_px=2.5):
    """Builds a feathered ribbon mask and curved UV flow vector along a polyline."""
    best_dist = np.full((H, W), 1e9, dtype=np.float32)
    best_hw = np.ones((H, W), dtype=np.float32)
    sum_w = np.zeros((H, W), dtype=np.float32)
    sum_tx = np.zeros((H, W), dtype=np.float32)
    sum_ty = np.zeros((H, W), dtype=np.float32)

    for i in range(len(pts) - 1):
        x0, y0 = pts[i]
        x1, y1 = pts[i + 1]
        w0, w1 = half_widths[i], half_widths[i + 1]
        dx_uv, dy_uv = x1 - x0, y1 - y0
        sx, sy = dx_uv * ASPECT, dy_uv
        seg_len2 = sx * sx + sy * sy
        if seg_len2 <= 1e-12:
            continue
        seg_len = math.sqrt(seg_len2)
        tx_uv, ty_uv = dx_uv / seg_len, dy_uv / seg_len

        px = (xn - x0) * ASPECT
        py = yn - y0
        t = np.clip((px * sx + py * sy) / seg_len2, 0.0, 1.0)
        cx = px - t * sx
        cy = py - t * sy
        dist = np.hypot(cx, cy)  # in normalized-height units (1.0 == H px)
        hw = (w0 + t * (w1 - w0)) * ASPECT  # half_widths are given in X fraction
        better = dist < best_dist
        best_dist = np.where(better, dist, best_dist)
        best_hw = np.where(better, hw, best_hw)

        # Soft tangent blending weight across segment joints
        w_seg = np.exp(-((dist / np.maximum(hw, 1e-4)) ** 2) * 1.5)
        sum_w += w_seg
        sum_tx += w_seg * tx_uv
        sum_ty += w_seg * ty_uv

    feather_uv = feather_px / float(H)
    mask = 1.0 - smoothstep(best_hw - feather_uv, best_hw + feather_uv, best_dist)
    tx = sum_tx / np.maximum(sum_w, 1e-6)
    ty = sum_ty / np.maximum(sum_w, 1e-6)
    tn = np.hypot(tx * ASPECT, ty)
    tx = np.where(tn > 1e-6, tx / np.maximum(tn, 1e-6), 0.0)
    ty = np.where(tn > 1e-6, ty / np.maximum(tn, 1e-6), 0.0)
    return mask, tx * speed, ty * speed


# Edge protection: fade motion near sharp silhouettes (mountain peaks, castle stonework, moons).
lum = src[..., 0] * 0.299 + src[..., 1] * 0.587 + src[..., 2] * 0.114
gy, gx = np.gradient(lum)
edge = gaussian_blur(np.hypot(gx, gy), 2.0)
protect = 1.0 - np.clip(edge * 16.0, 0.0, 1.0) * 0.92

# Cool-bright water pixel affinity: keeps dark foreground boulders static inside waterfall regions.
cool = src[..., 2] - src[..., 0]
water_affinity = gaussian_blur(
    smoothstep(0.20, 0.40, lum) * smoothstep(-0.08, 0.03, cool), 1.0
)

# Splitting boulders inside the main waterfall: excluded from both water mask and flow.
boulders = np.clip(
    ellipse_mask(0.406, 0.778, 0.010, 0.016, 2.5)
    + ellipse_mask(0.429, 0.824, 0.008, 0.013, 2.0),
    0.0,
    1.0,
)

# 1. Far-left valley waterfall (taper flow at top lip and base so crest elevation stays fixed)
m_left, fx_left, fy_left = polyline_ribbon(
    [(0.108, 0.568), (0.109, 0.625), (0.106, 0.710), (0.103, 0.798)],
    [0.009, 0.012, 0.014, 0.016],
    speed=0.009,
    feather_px=2.2,
)
# Clip cleanly left of the foreground dark cliff edge (0.118, 0.73) -> (0.095, 0.81)
m_left *= 1.0 - halfspace_clip(0.118, 0.73, 0.095, 0.81, keep_right=False, feather_px=2.5) * smoothstep(0.71, 0.74, yn)
m_left_fade = smoothstep(0.568, 0.600, yn) * (1.0 - smoothstep(0.755, 0.802, yn))

# 2. Main upper waterfall (under bridge arch; strictly below y = 0.614, flow tapered off arch lip)
m_mup, fx_mup, fy_mup = polyline_ribbon(
    [(0.428, 0.614), (0.422, 0.665), (0.420, 0.730), (0.420, 0.775)],
    [0.014, 0.022, 0.024, 0.026],
    speed=0.013,
    feather_px=2.5,
)
m_mup *= smoothstep(0.610, 0.618, yn)
m_mup_fade = smoothstep(0.614, 0.648, yn)

# 3. Main lower waterfall — left cascade
m_ml_l, fx_ml_l, fy_ml_l = polyline_ribbon(
    [(0.400, 0.768), (0.376, 0.798), (0.362, 0.875), (0.348, 1.000)],
    [0.015, 0.018, 0.024, 0.034],
    speed=0.015,
    feather_px=3.0,
)

# 4a. Main lower waterfall — center cascade
m_ml_c, fx_ml_c, fy_ml_c = polyline_ribbon(
    [(0.426, 0.778), (0.415, 0.835), (0.408, 0.915), (0.402, 1.000)],
    [0.024, 0.024, 0.026, 0.030],
    speed=0.015,
    feather_px=3.0,
)

# 4b. Main lower waterfall — narrow right ribbon
m_ml_r, fx_ml_r, fy_ml_r = polyline_ribbon(
    [(0.440, 0.800), (0.436, 0.895), (0.430, 1.000)],
    [0.010, 0.012, 0.014],
    speed=0.015,
    feather_px=2.5,
)

# 5. Background castle waterfall (strictly y = 0.358..0.474 and left of castle wall x < 0.578 for y > 0.40)
m_bg, fx_bg, fy_bg = polyline_ribbon(
    [(0.563, 0.358), (0.558, 0.415), (0.554, 0.474)],
    [0.017, 0.020, 0.021],
    speed=0.009,
    feather_px=2.2,
)
m_bg *= smoothstep(0.356, 0.364, yn) * (1.0 - smoothstep(0.472, 0.480, yn))
m_bg *= 1.0 - smoothstep(0.574, 0.580, xn) * smoothstep(0.39, 0.41, yn)
m_bg_fade = smoothstep(0.358, 0.385, yn)

# 6. Right-side cascading waterfall (diagonal down-left following the chute)
m_right, fx_right, fy_right = polyline_ribbon(
    [(0.824, 0.550), (0.808, 0.600), (0.797, 0.660), (0.784, 0.720), (0.770, 0.735)],
    [0.010, 0.012, 0.013, 0.014, 0.012],
    speed=0.011,
    feather_px=2.2,
)
m_right_fade = smoothstep(0.550, 0.576, yn) * (1.0 - smoothstep(0.712, 0.732, yn))

FALL_PARTS = [
    (m_left, fx_left, fy_left, m_left_fade),
    (m_mup, fx_mup, fy_mup, m_mup_fade),
    (m_ml_l, fx_ml_l, fy_ml_l, 1.0),
    (m_ml_c, fx_ml_c, fy_ml_c, 1.0),
    (m_ml_r, fx_ml_r, fy_ml_r, 1.0),
    (m_bg, fx_bg, fy_bg, m_bg_fade),
    (m_right, fx_right, fy_right, m_right_fade),
]

water_raw = np.zeros((H, W), dtype=np.float32)
wsum_fx = np.zeros((H, W), dtype=np.float32)
wsum_fy = np.zeros((H, W), dtype=np.float32)
wsum_m = np.zeros((H, W), dtype=np.float32)
for m, fx_p, fy_p, lip_fade in FALL_PARTS:
    water_raw = np.maximum(water_raw, m)
    wsum_fx += m * fx_p * lip_fade
    wsum_fy += m * fy_p * lip_fade
    wsum_m += m

# Gate water by cool-bright pixel affinity and remove splitting boulders.
water_mask = np.clip(water_raw * (0.02 + 0.98 * water_affinity) * (1.0 - boulders), 0.0, 1.0)
water_flow_gate = smoothstep(0.08, 0.50, water_mask)
flow_x = np.where(wsum_m > 1e-5, (wsum_fx / np.maximum(wsum_m, 1e-5)) * water_flow_gate, 0.0)
flow_y = np.where(wsum_m > 1e-5, (wsum_fy / np.maximum(wsum_m, 1e-5)) * water_flow_gate, 0.0)

# Chimney smoke plumes: ALL THREE blow north-east, tapering and dissipating cleanly.
SMOKE = [
    ([(0.236, 0.392), (0.270, 0.325), (0.296, 0.270)], [0.006, 0.015, 0.020], 0.013),  # left tower chimney
    ([(0.822, 0.242), (0.855, 0.175), (0.872, 0.120)], [0.006, 0.016, 0.020], 0.014),  # upper-right castle chimney
    ([(0.888, 0.396), (0.925, 0.335), (0.965, 0.285)], [0.006, 0.015, 0.020], 0.014),  # far-right turret chimney
]
smoke_mask = np.zeros((H, W), dtype=np.float32)
smoke_fx = np.zeros((H, W), dtype=np.float32)
smoke_fy = np.zeros((H, W), dtype=np.float32)
smoke_w = np.zeros((H, W), dtype=np.float32)
for pts_s, widths_s, spd in SMOKE:
    m_s, tx_s, ty_s = polyline_ribbon(pts_s, widths_s, speed=spd, feather_px=6.5)
    p0, p1 = pts_s[0], pts_s[-1]
    dx, dy = (p1[0] - p0[0]) * ASPECT, (p1[1] - p0[1])
    L2 = dx * dx + dy * dy
    t_along = np.clip(((xn - p0[0]) * ASPECT * dx + (yn - p0[1]) * dy) / L2, 0.0, 1.0)
    # Fade smoothly at both the solid stone chimney lip and the dissipating plume tip.
    lip_fade = smoothstep(0.03, 0.15, t_along) * (1.0 - smoothstep(0.55, 1.0, t_along))
    m_s *= lip_fade
    smoke_mask = np.maximum(smoke_mask, m_s)
    smoke_fx += m_s * tx_s
    smoke_fy += m_s * ty_s
    smoke_w += m_s

smoke_flow_gate = smoothstep(0.05, 0.45, smoke_mask) * (0.15 + 0.85 * protect)
flow_x += np.where(smoke_w > 1e-5, (smoke_fx / np.maximum(smoke_w, 1e-5)) * smoke_flow_gate, 0.0)
flow_y += np.where(smoke_w > 1e-5, (smoke_fy / np.maximum(smoke_w, 1e-5)) * smoke_flow_gate, 0.0)

# Sky & clouds: strictly above the mountain/castle skyline, with logo & moons excluded.
sky_main = poly_mask(
    [
        (0.0, 0.0),
        (0.702, 0.0),
        (0.665, 0.095),
        (0.640, 0.145),
        (0.605, 0.205),
        (0.575, 0.205),
        (0.555, 0.230),
        (0.505, 0.190),
        (0.460, 0.290),
        (0.425, 0.295),
        (0.395, 0.340),
        (0.345, 0.340),
        (0.295, 0.335),
        (0.240, 0.300),
        (0.175, 0.345),
        (0.125, 0.265),
        (0.075, 0.305),
        (0.035, 0.255),
        (0.0, 0.305),
    ],
    feather=7.0,
)
sky_tr = poly_mask([(0.895, 0.0), (1.0, 0.0), (1.0, 0.105), (0.950, 0.055)], feather=5.0)
logo = poly_mask([(0.365, 0.008), (0.638, 0.008), (0.638, 0.175), (0.365, 0.175)], feather=6.0)
moon_lg = ellipse_mask(0.331, 0.165, 0.039, 0.066, feather=5.0)
moon_sm = ellipse_mask(0.386, 0.228, 0.023, 0.040, feather=4.0)

sky_raw = np.clip(np.maximum(sky_main, sky_tr) - logo - moon_lg - moon_sm, 0.0, 1.0)
sky_parallax = 0.35 + 0.65 * np.clip(1.0 - yn / 0.34, 0.0, 1.0)
sky_weight = sky_raw * protect * sky_parallax
# Let the left smoke plume own its flow where it overlaps the sky.
sky_weight *= 1.0 - np.clip(smoke_mask * 1.5, 0.0, 1.0)
# Threshold negligible weights to exact 0 so static peaks & title encode as exact 128.
sky_weight = np.where(sky_weight < 0.02, 0.0, sky_weight)
flow_x += sky_weight * 0.012
flow_y += sky_weight * (-0.0015)

# Plunge-pool mist zones (masks.b), clipped off stone parapets & foreground dark rocks.
mist_left = ellipse_mask(0.092, 0.808, 0.050, 0.044, feather=8.0)
mist_left *= 1.0 - halfspace_clip(0.118, 0.73, 0.095, 0.81, keep_right=False, feather_px=4.0) * smoothstep(0.73, 0.77, yn)
mist_mup = ellipse_mask(0.415, 0.778, 0.038, 0.022, feather=6.0)
mist_mlo = ellipse_mask(0.392, 0.968, 0.068, 0.048, feather=9.0)
mist_bg = ellipse_mask(0.556, 0.464, 0.024, 0.015, feather=5.0) * (1.0 - smoothstep(0.470, 0.477, yn))
mist_rt = ellipse_mask(0.782, 0.716, 0.022, 0.015, feather=5.0) * (1.0 - smoothstep(0.722, 0.730, yn))
mist_mask = np.clip(mist_left + mist_mup + mist_mlo + mist_bg + mist_rt, 0.0, 1.0)

# Lit windows, grand portals, lower-right torches, and chimney embers (masks.r, masks.g, masks.a).
r, g, b = src[..., 0], src[..., 1], src[..., 2]
warm_binary = (r > 0.50) & (g > 0.28) & (b < 0.68) & ((r - b) > 0.22) & ((g - b) > 0.08)
# Explicit chimney ember dots so the glowing flue tips flicker subtly too
embers = np.zeros((H, W), dtype=bool)
for ex, ey in [(0.236, 0.394), (0.888, 0.398)]:
    embers |= ((xn - ex) * ASPECT) ** 2 + (yn - ey) ** 2 <= (0.0045 ** 2)

# 2x2 binary opening on warm_binary preserves narrow 2px castle windows while removing isolated 1px speckles.
er2 = warm_binary[:-1, :-1] & warm_binary[:-1, 1:] & warm_binary[1:, :-1] & warm_binary[1:, 1:]
opened = np.zeros((H, W), dtype=bool)
opened[:-1, :-1] |= er2
opened[:-1, 1:] |= er2
opened[1:, :-1] |= er2
opened[1:, 1:] |= er2
light_bin = opened | embers

# 4-connected component labeling (pure NumPy + BFS over active pixels).
labels = np.zeros((H, W), dtype=np.int32)
ys, xs = np.nonzero(light_bin)
nlab = 0
keep_ids = []
cluster_is_torch = {}
cluster_phase = {}

for sy0, sx0 in zip(ys.tolist(), xs.tolist()):
    if labels[sy0, sx0] != 0:
        continue
    nlab += 1
    q = deque([(sy0, sx0)])
    labels[sy0, sx0] = nlab
    coords = []
    while q:
        cy, cx = q.popleft()
        coords.append((cy, cx))
        if cy > 0 and light_bin[cy - 1, cx] and labels[cy - 1, cx] == 0:
            labels[cy - 1, cx] = nlab
            q.append((cy - 1, cx))
        if cy + 1 < H and light_bin[cy + 1, cx] and labels[cy + 1, cx] == 0:
            labels[cy + 1, cx] = nlab
            q.append((cy + 1, cx))
        if cx > 0 and light_bin[cy, cx - 1] and labels[cy, cx - 1] == 0:
            labels[cy, cx - 1] = nlab
            q.append((cy, cx - 1))
        if cx + 1 < W and light_bin[cy, cx + 1] and labels[cy, cx + 1] == 0:
            labels[cy, cx + 1] = nlab
            q.append((cy, cx + 1))

    if len(coords) >= 4:
        keep_ids.append(nlab)
        mean_x = sum(c[1] for c in coords) / (len(coords) * float(W))
        mean_y = sum(c[0] for c in coords) / (len(coords) * float(H))
        in_torch_alcove = (0.75 <= mean_x <= 0.85) and (0.77 <= mean_y <= 0.87)
        near_chimney_ember = (
            math.hypot((mean_x - 0.236) * ASPECT, mean_y - 0.394) < 0.012
            or math.hypot((mean_x - 0.888) * ASPECT, mean_y - 0.398) < 0.012
        )
        is_torch = in_torch_alcove or near_chimney_ember
        cluster_is_torch[nlab] = is_torch
        h = (len(keep_ids) * 0.61803398875) % 1.0
        # Calm windows/halls in [0.06, 0.54]; lively torches/embers in [0.62, 0.98]
        cluster_phase[nlab] = (0.62 + 0.36 * h) if is_torch else (0.06 + 0.48 * h)
    else:
        for cy, cx in coords:
            labels[cy, cx] = 0

# Smooth fire mask using warm pixel intensity ramp so edges anti-alias naturally.
warm_strength = smoothstep(0.46, 0.68, r) * smoothstep(0.18, 0.36, r - b)
fire_seed = np.where(labels > 0, np.maximum(warm_strength, embers.astype(np.float32) * 0.85), 0.0)
fire_mask = np.clip(gaussian_blur(fire_seed, 0.8), 0.0, 1.0)

# Multi-radius warm stone glow, boosted inside the lower-right torch grotto.
glow_raw = 0.65 * gaussian_blur(fire_mask, 4.0) + 0.55 * gaussian_blur(fire_mask, 14.0)
glow_mask = glow_raw / (float(glow_raw.max()) + 1e-6)
grotto = smoothstep(0.73, 0.77, xn) * (1.0 - smoothstep(0.83, 0.87, xn)) * smoothstep(0.75, 0.79, yn) * (
    1.0 - smoothstep(0.86, 0.90, yn)
)
glow_mask = np.clip(glow_mask * (1.0 + 0.35 * grotto), 0.0, 1.0)

# Voronoi-dilate cluster ID across glow > 0.015 (~36px max) so every window's halo flickers in sync with it.
vor_id = labels.copy()
allowed = glow_mask > 0.015
for step in range(36):
    empty = (vor_id == 0) & allowed
    if not empty.any():
        break
    cand = np.zeros_like(vor_id)
    # 4-cardinal neighbors every step; diagonals on even steps for isotropic octagonal Voronoi
    cand[1:, :] = np.where(cand[1:, :] == 0, vor_id[:-1, :], cand[1:, :])
    cand[:-1, :] = np.where(cand[:-1, :] == 0, vor_id[1:, :], cand[:-1, :])
    cand[:, 1:] = np.where(cand[:, 1:] == 0, vor_id[:, :-1], cand[:, 1:])
    cand[:, :-1] = np.where(cand[:, :-1] == 0, vor_id[:, 1:], cand[:, :-1])
    if step % 2 == 0:
        cand[1:, 1:] = np.where(cand[1:, 1:] == 0, vor_id[:-1, :-1], cand[1:, 1:])
        cand[1:, :-1] = np.where(cand[1:, :-1] == 0, vor_id[:-1, 1:], cand[1:, :-1])
        cand[:-1, 1:] = np.where(cand[:-1, 1:] == 0, vor_id[1:, :-1], cand[:-1, 1:])
        cand[:-1, :-1] = np.where(cand[:-1, :-1] == 0, vor_id[1:, 1:], cand[:-1, :-1])
    vor_id = np.where(empty & (cand > 0), cand, vor_id)

phase_lut = np.zeros(nlab + 1, dtype=np.float32)
for cid, ph in cluster_phase.items():
    phase_lut[cid] = ph
cluster_meta = phase_lut[vor_id]


def encode_flow_u8(v):
    # Exact 0.0 -> 128 in UNORM8 (128/255 decoded in shader).
    return np.clip(np.round(v / FLOW_SCALE * 127.0 + 128.0), 1, 255).astype(np.uint8)


def to_u8(v):
    return np.clip(np.round(v * 255.0), 0, 255).astype(np.uint8)


def save_tex_u8(name, rgba_u8):
    out = path.with_name(name)
    Image.fromarray(rgba_u8, mode="RGBA").save(out, format="PNG")
    print(f"{out} ({out.stat().st_size} bytes)")


flow_u8 = np.dstack([
    encode_flow_u8(flow_x),
    encode_flow_u8(flow_y),
    to_u8(water_mask),
    to_u8(smoke_mask),
])
masks_u8 = np.dstack([
    to_u8(fire_mask),
    to_u8(glow_mask),
    to_u8(mist_mask),
    to_u8(cluster_meta),
])

save_tex_u8("hailstone_flow.tex", flow_u8)
save_tex_u8("hailstone_masks.tex", masks_u8)
print(
    f"clusters kept: {len(keep_ids)} of {nlab} "
    f"(torches/embers: {sum(1 for cid in keep_ids if cluster_is_torch[cid])})"
)
