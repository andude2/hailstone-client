#version 450

// The shipped splash (pictures/hailstone.jpg) come alive, as a cinemagraph: its own pixels move through a
// spatially-dephased symmetric two-phase flow map (tools/gen_splash_flow.py), with exact neutral flow
// (128/255) keeping the title, moons, mountains and stonework razor sharp. Flow-aligned foam streaks and
// moonlight glints run down the curved waterfalls; plunge-pool mist and north-east chimney smoke billow
// softly; twilight clouds drift above the skyline; castle windows breathe and open torches dance each at its
// own Voronoi-propagated phase; and sparse frost motes drift through the mountain air. Every rate is an exact
// integer number of cycles per period so the 16-second loop has no seam.

layout(location = 0) in struct { vec4 color; vec2 uv; } inv;
layout(location = 0) out vec4 fColor;

layout(set = 0, binding = 0) uniform texture2D sTexture; // ImGui's, bound by its draw commands (the image and,
layout(set = 1, binding = 0) uniform sampler sSampler;   // in set 1, the sampler: split since ImGui 1.92.8)
layout(set = 2, binding = 0) uniform sampler2D u_flow;   // hailstone_flow.tex: rg flow, b water, a smoke
layout(set = 2, binding = 1) uniform sampler2D u_masks;  // hailstone_masks.tex: r fire, g glow, b mist, a cluster phase
layout(push_constant) uniform SplashPush {
    vec4 imguiPc; // ImGui's vertex scale and translate, pushed by its backend; not read here
    vec4 params;  // x: loop phase 0..1; yz: picture texel size (1/W, 1/H); w: unused
} pc;

const float kFlowScale = 0.04; // FLOW_SCALE in tools/gen_splash_flow.py
const float kTau = 6.28318530718;

float hash2(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// Tileable value noise: repeats every `period` units; shifting by an integer multiple of `period` per loop
// guarantees bit-exact continuity across phase = 0 -> 1.
float vnoise(vec2 p, vec2 period) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    vec2 i0 = mod(i, period);
    vec2 i1 = mod(i + 1.0, period);
    float a = hash2(i0);
    float b = hash2(vec2(i1.x, i0.y));
    float c = hash2(vec2(i0.x, i1.y));
    float d = hash2(i1);
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

float fbm3(vec2 p, vec2 period) {
    float v = 0.0;
    float a = 0.5;
    for (int k = 0; k < 3; ++k) {
        v += a * vnoise(p, period);
        p *= 2.0;
        period *= 2.0;
        a *= 0.5;
    }
    return v;
}

float snowLayer(vec2 auv, float phase, float gridScale, vec2 periodCells, float radius, float seedOffset) {
    // Shifting by exact integer `periodCells` per loop wraps mod(cell, periodCells) seamlessly at phase = 1.
    vec2 p = auv * gridScale - periodCells * phase;
    vec2 baseCell = floor(p);
    vec2 f = fract(p);
    float acc = 0.0;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            vec2 off = vec2(float(dx), float(dy));
            vec2 nc = mod(baseCell + off, periodCells);
            float h = hash2(nc + seedOffset);
            if (h > 0.915) {
                float hx = hash2(nc * 1.7 + seedOffset + 3.1);
                float hy = hash2(nc * 2.3 + seedOffset + 7.7);
                float sway = 0.14 * sin(kTau * (phase + hx));
                vec2 center = off + vec2(0.25 + 0.50 * hx + sway, 0.25 + 0.50 * hy);
                float d = length(f - center);
                float mote = smoothstep(radius, radius * 0.15, d);
                float twinkle = 0.80 + 0.20 * sin(kTau * (2.0 * phase + hy));
                acc += mote * (0.45 + 0.55 * fract(h * 19.3)) * twinkle;
            }
        }
    }
    return min(acc, 1.0);
}

void main() {
    vec2 uv = inv.uv.st;
    float phase = pc.params.x;
    float aspect = pc.params.z / max(pc.params.y, 1e-6);
    vec2 auv = vec2(uv.x * aspect, uv.y);

    vec4 flowTex = texture(u_flow, uv);
    vec4 masks = texture(u_masks, uv);
    // Exact zero decoding around 128/255 so static regions never drift.
    vec2 flow = (flowTex.rg - vec2(128.0 / 255.0)) * (255.0 / 127.0) * kFlowScale;
    if (dot(flow, flow) < 1e-8) flow = vec2(0.0);

    float water = flowTex.b;
    float smoke = flowTex.a;

    // Gentle, spatially-dephased two-phase advection (lips taper to 0 so elevation never shifts).
    vec4 col;
    if (dot(flow, flow) > 1e-8) {
        float cycles = (water > 0.005) ? 4.0 : 2.0;
        float dephase = 0.48 * fbm3(auv * 4.0, vec2(16.0));
        float pA = fract(cycles * phase + dephase);
        float pB = fract(pA + 0.5);
        float mRipple = (water > 0.005)
                            ? (vnoise(vec2(auv.x * 42.0, auv.y * 10.0 - 16.0 * phase), vec2(40.0, 16.0)) - 0.5)
                            : 0.0;
        vec2 rippleOff = water * vec2(0.0, 0.0020 * mRipple);
        vec4 colA = texture(sampler2D(sTexture, sSampler), uv - flow * (pA - 0.5) + rippleOff);
        vec4 colB = texture(sampler2D(sTexture, sSampler), uv - flow * (pB - 0.5) + rippleOff);
        float blend = smoothstep(0.10, 0.90, abs(pA * 2.0 - 1.0));
        col = mix(colA, colB, blend);
    } else {
        col = texture(sampler2D(sTexture, sSampler), uv);
    }

    // Continuous 3-layer scrolling waterfall curtains & moonlight glints (zero crossfade, zero reset).
    if (water > 0.005) {
        float lean = clamp(flow.x * aspect / max(flow.y, 0.004), -0.45, 0.45);
        vec2 wuv = vec2(auv.x - (auv.y - 0.65) * lean * 0.65, auv.y);
        float warp = (vnoise(vec2(wuv.x * 16.0, wuv.y * 6.0 - 12.0 * phase), vec2(16.0, 12.0)) - 0.5) * 0.016;
        float surge = fbm3(vec2((wuv.x + warp) * 22.0, wuv.y * 4.5 - 9.0 * phase), vec2(24.0, 9.0));
        float ribbons = fbm3(vec2((wuv.x - warp * 1.3) * 44.0, wuv.y * 7.5 - 18.0 * phase), vec2(40.0, 18.0));
        float fine = vnoise(vec2((wuv.x + warp * 0.7) * 92.0, wuv.y * 12.0 - 30.0 * phase), vec2(72.0, 30.0));
        float body = (surge * 0.52 + ribbons * 0.34 + fine * 0.14) * 2.0 - 1.0;
        float whitewater = smoothstep(0.54, 0.88, surge * 0.45 + ribbons * 0.40 + fine * 0.15);
        float sparkle = smoothstep(0.76, 0.96, ribbons * 0.5 + fine * 0.5);
        float baseLum = dot(col.rgb, vec3(0.299, 0.587, 0.114));
        float crestMask = smoothstep(0.10, 0.50, baseLum);
        float leftBoost = 1.0 + 0.15 * (1.0 - smoothstep(0.16, 0.24, uv.x));
        col.rgb *= 1.0 + water * crestMask * leftBoost * (0.20 * body);
        col.rgb += water * crestMask * leftBoost *
                   (0.22 * whitewater * vec3(0.84, 0.92, 1.0) + 0.16 * sparkle * vec3(0.92, 0.96, 1.0));
    }

    // Billowing plunge-pool mist rising softly at the falls' feet.
    if (masks.b > 0.005) {
        float m1 = fbm3(auv * 16.0 + vec2(-4.0, 4.0) * phase, vec2(4.0, 4.0));
        vec2 rotAuv = vec2(auv.x * 0.866 - auv.y * 0.5, auv.x * 0.5 + auv.y * 0.866);
        float m2 = fbm3(rotAuv * 18.0 + vec2(0.0, 3.0) * phase, vec2(6.0, 3.0));
        float mistN = smoothstep(0.22, 0.80, 0.55 * m1 + 0.45 * m2);
        col.rgb = mix(col.rgb, vec3(0.76, 0.84, 0.96), masks.b * mistN * 0.14);
    }

    // Curling volumetric wisps along the north-east chimney smoke plumes.
    if (smoke > 0.005) {
        vec2 wdir = normalize(vec2(0.45, -0.89));
        vec2 wperp = vec2(-wdir.y, wdir.x);
        vec2 wuv = vec2(dot(auv, wperp), dot(auv, wdir));
        float curl = 0.014 * sin(kTau * (wuv.y * 8.0 - 4.0 * phase));
        float s1 = fbm3(vec2((wuv.x + curl) * 28.0, wuv.y * 24.0 - 4.0 * phase), vec2(8.0, 4.0));
        float s2 = vnoise(vec2((wuv.x - curl) * 44.0, wuv.y * 35.0 - 7.0 * phase), vec2(12.0, 7.0));
        float puff = (s1 * 0.65 + s2 * 0.35) - 0.48;
        col.rgb += smoke * puff * vec3(0.14, 0.13, 0.18);
    }

    // Subtle drifting twilight sky sheen & moon halo haze (mountains, moons and logo stay static).
    float skyWeight = clamp(length(flow) * 90.0, 0.0, 1.0) * (1.0 - clamp(water * 3.0, 0.0, 1.0)) *
                      (1.0 - clamp(smoke * 3.0, 0.0, 1.0));
    if (skyWeight > 0.005) {
        float w1 = fbm3(auv * 7.5 + vec2(-4.0, 0.0) * phase, vec2(4.0, 8.0));
        vec2 skyRot = vec2(auv.x * 0.906 - auv.y * 0.423, auv.x * 0.423 + auv.y * 0.906);
        float w2 = vnoise(skyRot * 5.5 + vec2(-3.0, 0.0) * phase, vec2(3.0, 6.0));
        float wisp = 0.60 * w1 + 0.40 * w2;
        col.rgb += skyWeight * (wisp - 0.48) * vec3(0.055, 0.050, 0.085);
        float dMoon = length((uv - vec2(0.331, 0.165)) * vec2(aspect, 1.0));
        float moonHalo = smoothstep(0.18, 0.055, dMoon) * smoothstep(0.040, 0.075, dMoon);
        float hazeBreath = 0.5 + 0.5 * sin(kTau * (2.0 * phase + auv.x * 2.5));
        col.rgb += skyWeight * moonHalo * hazeBreath * vec3(0.025, 0.027, 0.042);
    }

    // Per-cluster independent castle firelight: gentle, unhurried warm hearth/torch flicker.
    float meta = masks.a;
    if (meta > 0.02) {
        bool isTorch = meta > 0.58;
        float seed = isTorch ? (meta - 0.62) / 0.36 : (meta - 0.06) / 0.48;
        vec3 headroom = max(vec3(1.0) - col.rgb, vec3(0.0));
        float flameWave = vnoise(vec2(auv.x * 24.0, auv.y * 14.0 - 6.0 * phase), vec2(24.0, 6.0)) * 2.0 - 1.0;
        if (!isTorch) {
            float w = 0.42 * sin(kTau * (3.0 * phase + seed)) +
                      0.28 * sin(kTau * (6.0 * phase + seed * 1.7)) +
                      0.19 * sin(kTau * (10.0 * phase + seed * 2.9)) +
                      0.11 * sin(kTau * (15.0 * phase + seed * 4.1));
            float f = clamp(w + 0.16 * flameWave, -1.0, 1.0);
            float dip = max(-f, 0.0);
            float surge = max(f, 0.0);
            col.rgb *= mix(vec3(1.0), vec3(1.0) - dip * vec3(0.11, 0.22, 0.34), masks.r);
            col.rgb += masks.r * headroom * surge * vec3(0.18, 0.12, 0.04);
            col.rgb *= 1.0 - masks.g * dip * 0.07;
            col.rgb += masks.g * (0.06 + 0.12 * (0.5 + 0.5 * f)) * vec3(1.0, 0.58, 0.18) * (0.45 + 0.55 * headroom);
        } else {
            float w = 0.38 * sin(kTau * (5.0 * phase + seed)) +
                      0.28 * sin(kTau * (11.0 * phase + seed * 1.9)) +
                      0.20 * sin(kTau * (17.0 * phase + seed * 3.1)) +
                      0.14 * sin(kTau * (23.0 * phase + seed * 4.3));
            float f = clamp(w + 0.22 * flameWave, -1.0, 1.0);
            float dip = max(-f, 0.0);
            float surge = max(f, 0.0);
            col.rgb *= mix(vec3(1.0), vec3(1.0) - dip * vec3(0.18, 0.34, 0.50), masks.r);
            col.rgb += masks.r * headroom * (0.05 + 0.24 * surge) * vec3(1.0, 0.56, 0.14);
            col.rgb *= 1.0 - masks.g * dip * 0.11;
            col.rgb += masks.g * (0.06 + 0.20 * (0.5 + 0.5 * f)) * vec3(1.0, 0.54, 0.16) * (0.45 + 0.55 * headroom);
        }
    }

    // Sparse, wind-swept frost motes drifting across the night air (sparing the logo).
    float logoClear = 1.0 - (smoothstep(0.35, 0.38, uv.x) * (1.0 - smoothstep(0.62, 0.65, uv.x)) *
                             (1.0 - smoothstep(0.15, 0.19, uv.y)));
    float snowFar = snowLayer(auv, phase, 26.0, vec2(7.0, 11.0), 0.052, 11.3);
    vec2 rotSnowAuv = vec2(auv.x * 0.978 + auv.y * 0.208, -auv.x * 0.208 + auv.y * 0.978);
    float snowMid = snowLayer(rotSnowAuv, phase, 18.0, vec2(5.0, 8.0), 0.082, 47.9);
    float snow = (snowFar * 0.13 + snowMid * 0.18) * logoClear;
    vec3 snowColor = mix(vec3(0.84, 0.90, 1.0), vec3(1.0, 0.80, 0.48), clamp(masks.g * 1.8, 0.0, 1.0));
    col.rgb += snow * snowColor;

    fColor = inv.color * col;
}
