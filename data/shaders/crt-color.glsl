//!HOOK OUTPUT
//!BIND HOOKED
//!DESC Lunduke CRT color TV

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Bryan Lunduke
//
// Consumer color tube at output resolution. Barrel, scanline mix, and the
// small flicker follow Lunduke Terminal (GPL-3.0-or-later): curvature 0.12
// (screenCurvature 0.30 * 0.4), scanline period of 3 logical pixels, and
// flicker of ±0.04 around 1. The shadow mask is a vertical RGB triad with a
// dimmer phosphor row, which is the slot mask of a consumer set rather than
// the terminal's text raster. kPixelScale is rewritten for HiDPI.

const float kPixelScale = 1.0;
const float kCurvature = 0.12;
const float kScan = 0.58;

float lv_hash(float n) {
    return fract(sin(n) * 43758.5453123);
}

float lv_frame() {
    // Casting the raw counter stops changing past the 24-bit mantissa.
    int wrapped = frame - 4096 * (frame / 4096);
    return float(wrapped);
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

vec3 lv_scan(vec3 t, float y_px) {
    float period = 3.0 * kPixelScale;
    float c = fract(y_px / period) * 2.0 - 1.0;
    float mask = 1.0 - abs(c);
    vec3 hi = ((1.0 + 0.30) - (0.2 * t)) * t;
    vec3 lo = ((1.0 - 0.30) + (0.1 * t)) * t;
    return mix(t, mix(lo, hi, mask), kScan);
}

vec3 lv_mask(vec3 rgb, vec2 frag_px) {
    float s = kPixelScale;
    float column = mod(floor(frag_px.x / s), 3.0);
    vec3 mask = vec3(0.84);
    if (column < 0.5)
        mask.r = 1.20;
    else if (column < 1.5)
        mask.g = 1.20;
    else
        mask.b = 1.20;
    // Gap between phosphor rows. Average mask is a bit under 1, so the
    // boost below puts a white pixel back near white.
    float row = mod(floor(frag_px.y / s), 3.0);
    if (row > 1.5)
        mask *= 0.78;
    return rgb * mask * 1.12;
}

float lv_round(vec2 uv, vec2 size) {
    float radius = 0.048 * min(size.x, size.y);
    vec2 p = (uv - vec2(0.5)) * size;
    vec2 q = abs(p) - (0.5 * size - vec2(radius));
    float d = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - radius;
    return 1.0 - smoothstep(-0.75, 1.25, d);
}

vec4 hook() {
    float s = kPixelScale;
    vec3 c = lv_at(vec2(0.0, 0.0));
    vec3 l = lv_at(vec2(-1.35 * s, 0.0));
    vec3 r = lv_at(vec2(1.35 * s, 0.0));
    vec3 u = lv_at(vec2(0.0, 1.35 * s));
    vec3 d = lv_at(vec2(0.0, -1.35 * s));
    vec3 soft = c * 0.58 + (l + r + u + d) * 0.105;
    // A little misconvergence, the terminal's rgb-shift idea at well under
    // a logical pixel of fringe.
    soft.r = mix(soft.r, r.r, 0.30);
    soft.b = mix(soft.b, l.b, 0.30);

    vec3 glow = lv_at(vec2(5.0 * s, 0.0));
    glow += lv_at(vec2(-5.0 * s, 0.0));
    glow += lv_at(vec2(0.0, 5.0 * s));
    glow += lv_at(vec2(0.0, -5.0 * s));
    soft += glow * 0.04;

    vec2 frag_px = HOOKED_pos * HOOKED_size;
    vec3 t = lv_scan(soft, frag_px.y);
    t = lv_mask(t, frag_px);
    float flick = 1.0 + (lv_hash(lv_frame() * 0.37) - 0.5) * 0.045;
    t *= flick;

    vec2 uv = HOOKED_pos;
    float dist = length((uv - vec2(0.5)) * vec2(1.06, 1.15));
    float vig = 1.0 - smoothstep(0.32, 1.05, dist);
    t *= mix(0.68, 1.0, vig);
    t += vec3(0.025 * (1.0 - dist) * (1.0 - dist));
    t *= lv_round(uv, HOOKED_size);
    return vec4(clamp(t, 0.0, 1.0), 1.0);
}
