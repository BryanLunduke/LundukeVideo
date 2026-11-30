//!HOOK OUTPUT
//!BIND HOOKED
//!DESC Lunduke CRT color TV VHS

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Bryan Lunduke
//
// CRT (Color TV) plus a watchable VHS pass. The tube (barrel 0.12, scanline
// period of 3 logical pixels, shadow mask, flicker) follows Lunduke Terminal
// the same way crt-color.glsl does. The tape part is horizontal chroma smear
// with a slight lag, a little tracking wobble in the shape of the terminal's
// horizontal-sync sine, grain, and a head-switch band on a few frames out of
// each minute of frames. frame is mpv's draw counter, so none of this asks
// for a redraw while playback is paused. kPixelScale is rewritten for HiDPI.

const float kPixelScale = 1.0;
const float kCurvature = 0.12;
const float kScan = 0.52;

float lv_hash(float n) {
    return fract(sin(n) * 43758.5453123);
}

float lv_frame() {
    // Casting the raw counter stops changing past the 24-bit mantissa.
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

vec3 lv_tap(vec2 base, float dx) {
    vec2 uv = base + vec2(dx, 0.0) * HOOKED_pt * kPixelScale;
    return lv_fetch(lv_barrel(uv));
}

vec3 lv_yuv(vec3 rgb) {
    float y = dot(rgb, vec3(0.299, 0.587, 0.114));
    return vec3(y, rgb.b - y, rgb.r - y);
}

vec3 lv_rgb(vec3 yuv) {
    float y = yuv.x;
    float u = yuv.y;
    float v = yuv.z;
    float r = y + v;
    float b = y + u;
    float g = (y - 0.299 * r - 0.114 * b) / 0.587;
    return vec3(r, g, b);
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
    vec3 mask = vec3(0.86);
    if (column < 0.5)
        mask.r = 1.16;
    else if (column < 1.5)
        mask.g = 1.16;
    else
        mask.b = 1.16;
    float row = mod(floor(frag_px.y / s), 3.0);
    if (row > 1.5)
        mask *= 0.84;
    return rgb * mask * 1.08;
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
    vec2 pos = HOOKED_pos;
    // Slight tracking wobble: the terminal's sin-along-y, at about a pixel
    // instead of the terminal slider's occasional multi-pixel hitch.
    float amp = 0.85 * s * HOOKED_pt.x;
    pos.x += sin(pos.y * 72.0 + lv_frame() * 0.41) * amp;
    pos.x += sin(pos.y * 11.0 + lv_frame() * 0.09) * amp * 0.65;
    pos.x += (lv_hash(lv_frame() * 0.17) - 0.5) * 0.55 * s * HOOKED_pt.x;

    // Head-switch noise: a few frames out of every 60, along the bottom.
    // The period is an integer so it does not collapse after a long playback.
    int band_i = frame - 60 * (frame / 60);
    float band = step(0.968, HOOKED_pos.y) * step(float(band_i), 3.5);
    if (band > 0.5) {
        float tear = lv_hash2(vec2(floor(HOOKED_pos.y * HOOKED_size.y), lv_frame()));
        pos.x += (tear - 0.5) * 9.0 * s * HOOKED_pt.x;
    }

    // Seven taps, written out so the shader stays valid on GLSL 1.30.
    // Luma stays near the center. Chroma uses the wide set and leans a
    // little to the right, which is the tape's color lag.
    vec3 t0 = lv_tap(pos, -8.0);
    vec3 t1 = lv_tap(pos, -4.0);
    vec3 t2 = lv_tap(pos, -2.0);
    vec3 t3 = lv_tap(pos, 0.0);
    vec3 t4 = lv_tap(pos, 2.0);
    vec3 t5 = lv_tap(pos, 4.0);
    vec3 t6 = lv_tap(pos, 8.0);
    vec3 y0 = lv_yuv(t0);
    vec3 y1 = lv_yuv(t1);
    vec3 y2 = lv_yuv(t2);
    vec3 y3 = lv_yuv(t3);
    vec3 y4 = lv_yuv(t4);
    vec3 y5 = lv_yuv(t5);
    vec3 y6 = lv_yuv(t6);
    float y = y2.x * 0.20 + y3.x * 0.60 + y4.x * 0.20;
    float chroma_u = y0.y * 0.05 + y1.y * 0.09 + y2.y * 0.14 + y3.y * 0.20 + y4.y * 0.22 + y5.y * 0.18 +
                     y6.y * 0.12;
    float chroma_v = y0.z * 0.05 + y1.z * 0.09 + y2.z * 0.14 + y3.z * 0.20 + y4.z * 0.22 + y5.z * 0.18 +
                     y6.z * 0.12;
    vec3 soft = lv_rgb(vec3(y, chroma_u, chroma_v));
    soft += (t1 + t5) * 0.045;

    vec2 frag_px = HOOKED_pos * HOOKED_size;
    vec3 t = lv_scan(soft, frag_px.y);
    t = lv_mask(t, frag_px);

    vec2 grain_px = floor(frag_px / s);
    float grain = lv_hash2(grain_px + vec2(lv_frame() * 19.0, lv_frame() * 5.0));
    t += (grain - 0.5) * 0.07;
    float flick = 1.0 + (lv_hash(lv_frame() * 0.29) - 0.5) * 0.06;
    t *= flick;

    if (band > 0.5) {
        float nz = lv_hash2(grain_px.yx + lv_frame());
        t = mix(t, vec3(nz), 0.45);
        t *= vec3(0.85, 0.9, 0.82);
    }

    vec2 uv = HOOKED_pos;
    float dist = length((uv - vec2(0.5)) * vec2(1.06, 1.15));
    float vig = 1.0 - smoothstep(0.32, 1.05, dist);
    t *= mix(0.70, 1.0, vig);
    t *= lv_round(uv, HOOKED_size);
    return vec4(clamp(t, 0.0, 1.0), 1.0);
}
