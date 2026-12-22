// Screen-space stage lights on the fighters, "Rim glow" mode (shaderfx.cpp runs it once per frame, after the
// fighters are drawn, onto the render target they were drawn to). Reads the fighter mask written by
// fighter_ps.hlsl. Each light makes the fighters' edges that face it glow in its colour: a fighter pixel with
// empty space towards the light (within the rim width) lights up, the nearer the edge the stronger.
//   key:   edges facing its direction; lights from behind (depth < 0) glow more
//   point: edges facing it, fading with distance (radius); behind -> stronger
//   floor: lower edges (light from below), only between its x range, optional water shimmer
// Tile borders don't matter here, so there are no seams.
//
// Blend (set by shaderfx): src * dest + dest, i.e. the target is brightened in proportion to its own colour
// (dark outlines stay dark, bright cloth / skin lights up).
//
// Built with fxc at build time (build.ps1) into rim_vs.h / rim_ps.h; hot-reloaded on the PC.

// Shared light constants (shaderfx.cpp LightCbFull; also normal_pass.hlsl, fighter_ps.hlsl).
cbuffer PartyLight : register(b5) {
    float4 gCommon;     // x = time (s), y = debug view, z = sprite texel px, w = number of lights
    float4 gNormal;     // normal maps: x = bevel (texels), y = roundness, z = detail, w = inner-edge weight
    float4 gExtra;      // x = smoothing texels, y = clip row (no light below it: Hero Clash panel), z = ambient level,
                        // w = rim width px
    float4 gAmbient;    // rgb = ambient colour (normal maps)
    float4 gLA[8];      // key: xy = direction (screen, y down), w = depth | point: xy = target px, z = radius px, w = depth
                        // | floor: -
    float4 gLB[8];      // rgb = colour x intensity x animation, a = type (0 key, 1 point, 2 floor)
    float4 gLC[8];      // floor: x = x0 px, y = x1 px, z = shimmer (0 none, 1 shimmer, 1 + n: + water reflections
                        // of amount n), w = shimmer speed
    float4 gStyle;      // x = side-glow step px (rim glow style: bold 0.3 x rim width, classic 1), yz = the stage
                        // origin in target px (water patterns are anchored to it), w = facing-aware sun strength (0..2)
    float4 gSnow;       // (normal_pass.hlsl)
    float4 gSnowF[6];
    float4 gTint;       // fighter tint (custom stage / its triggers): rgb = colour, a = amount 0..1
    float4 gTint2;      // x = glow (brighter, 0..1)
};
Texture2D<float4> tMask : register(t0);

struct VSOut { float4 pos : SV_Position; };

VSOut vs(uint id : SV_VertexID) {
    // one triangle covering the screen
    float2 p = float2((id << 1) & 2, id & 2);
    VSOut o;
    o.pos = float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

float M(int2 p, int2 size) {
    if (p.x < 0 || p.y < 0 || p.x >= size.x || p.y >= size.y) return 0.0;
    return tMask.Load(int3(p, 0)).r;
}
// The fighter's facing at p: +1 right, -1 left (mask g, fighter_ps.hlsl; blended with r, so compare the two)
float Facing(int2 p) { float2 m = tMask.Load(int3(p, 0)).rg; return m.g > 0.5 * m.r ? 1.0 : -1.0; }

// Distance (as 1 .. 0) to the nearest empty mask pixel from p along dir, within R px; 0 if none.
float Edge(int2 p, int2 size, float2 dir, float R) {
    [loop] for (int k = 1; k <= 32; k++) {
        if (k > R) break;
        if (M(p + int2(round(dir * k)), size) < 0.5) return 1.0 - (k - 1) / R;
    }
    return 0.0;
}

// Light off water / glowing liquid: a moving interference pattern.
float Shimmer(float2 p, float t, float speed) {
    float a = sin(p.x * 0.045 + t * 2.1 * speed) * sin(p.y * 0.06 - t * 1.7 * speed);
    float b = sin((p.x + p.y) * 0.031 - t * 2.9 * speed);
    return 0.65 + 0.35 * saturate(0.5 + 0.5 * (a * 0.6 + b * 0.4));
}

// Water reflections (caustics) moving over the whole fighter: bright wavy lines, 0..~1. One pattern tile ~56 sprite
// texels (sc = texel px). Also in normal_pass.hlsl. (2026-11-25, TheSplitScreenGuy: "as if the pool water was reflecting on them")
float Caustic(float2 px, float t, float sc) {
    float2 pp = fmod(px / (sc * 56.0) * 6.2831, 6.2831) - 250.0;
    float2 q = pp;
    float c = 1.0;
    const float inten = 0.005;
    [unroll] for (int n = 0; n < 4; n++) {
        float tt = t * (1.0 - 3.5 / float(n + 1));
        q = pp + float2(cos(tt - q.x) + sin(tt + q.y), sin(tt - q.y) + cos(tt + q.x));
        c += 1.0 / length(float2(pp.x / (sin(q.x + tt) / inten), pp.y / (cos(q.y + tt) / inten)));
    }
    c /= 4.0;
    c = 1.17 - pow(abs(c), 1.4);
    return saturate(pow(abs(c), 5.0));
}

float4 ps(VSOut i) : SV_Target {
    int2 size;
    tMask.GetDimensions(size.x, size.y);
    int2 p = int2(i.pos.xy);
    if (i.pos.y > gExtra.y) discard;   // the Hero Clash panel (drawn before this pass) stays as it is
    float here = M(p, size);
    if (here < 0.5) discard;
    float R = max(gExtra.w, 1.0);
    // water patterns: relative to the stage origin, in sprite texels x 4.2 (as normal_pass.hlsl: no constant offset)
    float2 wp = (i.pos.xy - gStyle.yz) * (4.2 / max(gCommon.z, 1.0));
    float t = gCommon.x;
    const float face = Facing(p);
    float3 sum = 0.0;
    float dbg = 0.0;
    int n = int(gCommon.w);
    [loop] for (int li = 0; li < 8; li++) {
        if (li >= n) break;
        float type = gLB[li].a;
        float3 col = gLB[li].rgb;
        float2 dir;
        float w = 1.0;
        float rr = R;   // this light's rim width
        if (type < 0.5) {                       // key
            dir = normalize(gLA[li].xy + 1e-5);
            w = 1.0 + max(0.0, -gLA[li].w) * 0.8;
            // facing-aware sun (TheSplitScreenGuy idea, 2026-11-26): back to the sun = a stronger, wider rim on the sun side;
            // facing it = a softer rim (the broad front light is normal_pass's job). a: +1 facing, -1 back to it
            float a = clamp(face * dir.x * gStyle.w, -1.0, 1.0);
            w *= 1.0 + 0.9 * max(-a, 0.0) - 0.45 * max(a, 0.0);
            rr = R * (1.0 + 0.6 * max(-a, 0.0));
        } else if (type < 1.5) {                // point
            float2 v = gLA[li].xy - i.pos.xy;
            float d = length(v);
            float rad = max(gLA[li].z, 1.0);
            float at = saturate(1.0 - d / rad);
            w = at * at * (1.0 + max(0.0, -gLA[li].w) * 0.8);
            if (w <= 0.001) continue;
            dir = v / max(d, 1e-3);
        } else {                                // floor
            float edge = max(R * 2.5, 8.0);
            w = smoothstep(gLC[li].x - edge, gLC[li].x + edge, i.pos.x) * (1.0 - smoothstep(gLC[li].y - edge, gLC[li].y + edge, i.pos.x));
            if (w <= 0.001) continue;
            if (gLC[li].z > 0.5) w *= Shimmer(wp, t, gLC[li].w);
            if (gLC[li].z > 1.05)   // water reflections over the whole fighter (amount = z - 1)
                sum += col * Caustic(wp, t * 0.5 * gLC[li].w, 4.2) * w * (gLC[li].z - 1.0) * 1.8;
            dir = float2(0.0, 1.0);
        }
        float e = Edge(p, size, dir, rr);
        // a softer wrap from the two sides of the direction: classic 1 and 2 px out (the first lava rim),
        // bold 0.3 and 0.6 rim widths out (wider, brighter)
        float2 side = float2(dir.y, -dir.x);
        float s = 0.0;
        float step = gStyle.x > 0.0 ? gStyle.x : 1.0;
        [unroll] for (int k = 1; k <= 2; k++) {
            float hl = M(p + int2(round((dir + side) * k * step)), size) < 0.5 ? 1.0 : 0.0;
            float hr = M(p + int2(round((dir - side) * k * step)), size) < 0.5 ? 1.0 : 0.0;
            s = max(s, (hl + hr) * 0.3 * (1.0 - (k - 1) / 2.0));
        }
        float g = saturate(e + s);
        g = g * g * (3.0 - 2.0 * g);   // soft falloff
        sum += col * g * w;
        dbg = max(dbg, g * w);
    }
    if (gCommon.y > 1.5 && gCommon.y < 3.5) return float4(dbg, here, 0.0, 1.0) * 4.0;   // debug 2: rim amount (red glow)
    return float4(sum, 0.0);
}

// Fighter tint (TheSplitScreenGuy 2026-12-07: the fighters take on the stage's light - orange in the blaze, a blue-white flash with the
// lightning): over the fighter pixels, the colour there x lerp(1, tint, amount) x (1 + glow). Blend (shaderfx): src x dest x 2
// (DEST_COLOR + SRC_COLOR), so the output is half the multiplier (0..2).
float4 tint(VSOut i) : SV_Target {
    int2 size;
    tMask.GetDimensions(size.x, size.y);
    if (i.pos.y > gExtra.y) discard;
    if (M(int2(i.pos.xy), size) < 0.5) discard;
    float3 mul = lerp(float3(1.0, 1.0, 1.0), gTint.rgb, saturate(gTint.a)) * (1.0 + saturate(gTint2.x));
    return float4(saturate(mul * 0.5), 1.0);
}
