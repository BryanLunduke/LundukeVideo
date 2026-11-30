//!HOOK OUTPUT
//!BIND HOOKED
//!DESC Lunduke CRT black and white TV

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Bryan Lunduke
//
// Vintage monochrome tube, drawn at output resolution so the scanline pitch
// follows the window. The barrel, scanline mix, grey weights, and flicker
// follow Lunduke Terminal (GPL-3.0-or-later), which reimplemented the
// cool-retro-term 1.2.0 formulas:
//   barrel: cc = 0.5 - v; d = dot(cc, cc) * curvature; v - cc * (1 + d) * d
//   curvature = screenCurvature * 0.4, and screenCurvature 0.30 gives 0.12
//   scanlines: 1 - abs(fract(y / period) * 2 - 1), mixed with ±0.30
//   period is 3 logical pixels (Lunduke Terminal's scanlinePeriod)
//   grey = 0.21 R + 0.72 G + 0.04 B
//   flicker = 1 + (hash(frame) - 0.5) * 0.10
// Bloom is a short cross of samples rather than the terminal's wide
// Gaussian, so a software renderer can still finish a frame. frame advances
// only when mpv draws, so a paused picture does not keep animating.
// The player rewrites the kPixelScale assignment for the GTK scale factor.

const float kPixelScale = 1.0;
const float kCurvature = 0.12;
const float kScan = 0.72;

float lv_hash(float n) {
    return fract(sin(n) * 43758.5453123);
}

float lv_frame() {
    // Casting the raw counter stops changing past the 24-bit mantissa.
    // At 30 fps that is a few hours, and the grain freezes. Wrap in integers
    // first so the value that becomes a float stays exact.
    int wrapped = frame - 4096 * (frame / 4096);
    return float(wrapped);
}

float lv_hash2(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453123);
}

vec2 lv_barrel(vec2 v) {
    vec2 cc = vec2(0.5) - v;
    float d = dot(cc, cc) * kCurvature;
    return v - cc * (1.0 + d) * d;
}

vec3 lv_fetch(vec2 uv) {
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0)
        return vec3(0.0);
    return HOOKED_tex(uv).rgb;
}

vec3 lv_at(vec2 pixel_off) {
    vec2 uv = HOOKED_pos + HOOKED_pt * pixel_off;
    return lv_fetch(lv_barrel(uv));
}

float lv_grey(vec3 c) {
    return dot(c, vec3(0.21, 0.72, 0.04));
}

vec3 lv_scan(vec3 t, float y_px) {
    float period = 3.0 * kPixelScale;
    float c = fract(y_px / period) * 2.0 - 1.0;
    float mask = 1.0 - abs(c);
    vec3 hi = ((1.0 + 0.30) - (0.2 * t)) * t;
    vec3 lo = ((1.0 - 0.30) + (0.1 * t)) * t;
    return mix(t, mix(lo, hi, mask), kScan);
}

float lv_round(vec2 uv, vec2 size) {
    float radius = 0.055 * min(size.x, size.y);
    vec2 p = (uv - vec2(0.5)) * size;
    vec2 q = abs(p) - (0.5 * size - vec2(radius));
    float d = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - radius;
    return 1.0 - smoothstep(-0.75, 1.25, d);
}

vec4 hook() {
    float s = kPixelScale;
    vec3 center = lv_at(vec2(0.0, 0.0));
    vec3 glow = lv_at(vec2(3.0 * s, 0.0));
    glow += lv_at(vec2(-3.0 * s, 0.0));
    glow += lv_at(vec2(0.0, 3.0 * s));
    glow += lv_at(vec2(0.0, -3.0 * s));
    glow += lv_at(vec2(6.5 * s, 1.5 * s));
    glow += lv_at(vec2(-6.5 * s, -1.5 * s));

    float y = lv_grey(center);
    float halo = lv_grey(glow) * (1.0 / 6.0);
    // Slightly warm phosphor, the consumer black-and-white tube rather than
    // a green radar display.
    vec3 tint = vec3(1.0, 0.96, 0.90);
    vec3 t = vec3(y) * tint + vec3(halo) * tint * 0.24;
    float y_px = HOOKED_pos.y * HOOKED_size.y;
    t = lv_scan(t, y_px);

    vec2 grain_px = floor(HOOKED_pos * HOOKED_size / s);
    float grain = lv_hash2(grain_px + vec2(lv_frame() * 13.1, lv_frame() * 7.7));
    t += (grain - 0.5) * 0.05;
    float flick = 1.0 + (lv_hash(lv_frame() * 0.37) - 0.5) * 0.10;
    t *= flick;

    vec2 uv = HOOKED_pos;
    float dist = length((uv - vec2(0.5)) * vec2(1.08, 1.18));
    float vig = 1.0 - smoothstep(0.28, 1.02, dist);
    t *= mix(0.58, 1.0, vig);
    // Terminal ambientLight 0.2 * 0.2, a little lift in the middle.
    t += vec3(0.04 * (1.0 - dist) * (1.0 - dist));
    t *= lv_round(uv, HOOKED_size);
    return vec4(clamp(t, 0.0, 1.0), 1.0);
}
