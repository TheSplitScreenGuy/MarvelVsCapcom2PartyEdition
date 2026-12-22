// Screen-space normal-map lighting for the fighters ("Fighter lighting: Normal maps", shaderfx.cpp).
// The same recipe as the editor's light preview (index.html makeNormals), worked out per frame in screen pixels
// on the fighter mask (fighter_ps.hlsl target 1) and a copy of the frame (the fighters' colours):
//   pass 1 (psHeight): height per fighter pixel = a rounded bevel from the silhouette + a bevel from part edges
//                      (where the material changes: skin / cloth / ...; dark outline pixels) + soft brightness
//                      detail; written to a float target
//   pass 2 (psLight):  normals = slopes of that height (Sobel, one sprite texel apart), lit by the stage light;
//                      "keep art shading": parts facing you keep their painted shading, the light works on the
//                      sides and edges. Written over the fighter pixels.
// Distances are measured in sprite texels: one texel of the game's 480-line picture = gScale screen px.
// Built with fxc at build time (normal_h_ps.h / normal_l_ps.h); hot-reloaded on the PC.

// Shared light constants (layout and meaning: rim_pass.hlsl).
cbuffer PartyLight : register(b5) {
    float4 gCommon;     // x = time (s), y = debug view, z = sprite texel px, w = number of lights
    float4 gNormal;     // x = bevel (texels), y = roundness, z = detail, w = inner-edge weight
    float4 gExtra;      // x = smoothing texels (1..4, editor slider), y = clip row (Hero Clash panel), z = ambient
                        // level, w = rim width px
    float4 gAmbient;    // rgb = ambient colour
    float4 gLA[8];
    float4 gLB[8];
    float4 gLC[8];
    float4 gStyle;   // yz = the stage origin in target px (water patterns are anchored to it); see rim_pass.hlsl
    float4 gSnow;    // x = snow on upward-facing parts (0..1; glacier), y = fighters in gSnowF, z = Hero Clash zoom
    float4 gSnowF[6];   // per fighter: x = screen x (target px), y = its snow amount 0..1 (0 after a hyper)
};
Texture2D<float4> tMask   : register(t0);
Texture2D<float4> tScene  : register(t1);
Texture2D<float>  tHeight : register(t2);

struct VSOut { float4 pos : SV_Position; };
VSOut vs(uint id : SV_VertexID) {
    float2 p = float2((id << 1) & 2, id & 2);
    VSOut o;
    o.pos = float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

int2 Size() { int2 s; tMask.GetDimensions(s.x, s.y); return s; }
bool In(int2 p, int2 s) { return p.x >= 0 && p.y >= 0 && p.x < s.x && p.y < s.y; }
float MaskAt(int2 p, int2 s) { return In(p, s) ? tMask.Load(int3(p, 0)).r : 0.0; }
float3 SceneAt(int2 p) { return tScene.Load(int3(p, 0)).rgb; }
// The fighter's facing at p: +1 right, -1 left (mask g, fighter_ps.hlsl; blended with r, so compare the two)
float Facing(int2 p) { float2 m = tMask.Load(int3(p, 0)).rg; return m.g > 0.5 * m.r ? 1.0 : -1.0; }
float Lum(float3 c) { return dot(c, float3(0.3, 0.59, 0.11)); }

// material: greys / whites one group, coloured ones by hue (as the editor)
float2 Mat(float3 c) {   // x = hue (0..1), y = 1 for neutral
    float mx = max(c.r, max(c.g, c.b)), mn = min(c.r, min(c.g, c.b));
    float s = mx > 0.0 ? (mx - mn) / mx : 0.0;
    float h = 0.0;
    if (mx > mn) {
        if (mx == c.r) h = (c.g - c.b) / (mx - mn);
        else if (mx == c.g) h = 2.0 + (c.b - c.r) / (mx - mn);
        else h = 4.0 + (c.r - c.g) / (mx - mn);
        h = frac(h / 6.0);
    }
    return float2(h, s < 0.22 ? 1.0 : 0.0);
}
bool SameMat(float2 ma, float3 b) {   // ma = Mat(a), worked out once by the caller
    float2 mb = Mat(b);
    if (ma.y > 0.5 || mb.y > 0.5) return ma.y == mb.y;
    float d = abs(ma.x - mb.x);
    return min(d, 1.0 - d) < 16.0 / 360.0;
}
bool Outline(float3 c) { return Lum(c) < 0.10; }

float Prof(float d, float bev) {   // circular bevel, flat past bev
    float t = saturate((d - 0.5) / bev);
    float s = 1.0 - (1.0 - t) * (1.0 - t);
    return bev * sqrt(max(s, 0.0));
}

static const float2 kDirs[12] = {
    float2(1, 0), float2(0.866, 0.5), float2(0.5, 0.866), float2(0, 1), float2(-0.5, 0.866), float2(-0.866, 0.5),
    float2(-1, 0), float2(-0.866, -0.5), float2(-0.5, -0.866), float2(0, -1), float2(0.5, -0.866), float2(0.866, -0.5)};

// pass 1: height
float psHeight(VSOut i) : SV_Target {
    int2 s = Size();
    int2 p = int2(i.pos.xy);
    if (MaskAt(p, s) < 0.5) return 0.0;
    float sc = max(gCommon.z, 1.0);
    float bev = max(gNormal.x, 1.0);
    float3 here = SceneAt(p);
    bool hereLine = Outline(here);
    const float2 hereMat = Mat(here);   // (once, not per neighbour: 2026-12-17 Deck speed-up)
    // distance (in sprite texels) to the silhouette (D) and to a part edge or the silhouette (Di): ring search
    float D = bev + 1.0, Di = bev + 1.0;
    [loop] for (int r = 1; r <= 12; r++) {
        if (r > bev + 0.5 || D <= bev) break;
        [unroll] for (int k = 0; k < 12; k++) {
            int2 q = p + int2(round(kDirs[k] * r * sc));
            if (MaskAt(q, s) < 0.5) { D = min(D, r); Di = min(Di, r); }
            else if (Di > bev) {
                float3 c = SceneAt(q);
                if ((Outline(c) && !hereLine) || (!Outline(c) && !hereLine && !SameMat(hereMat, c))) Di = min(Di, r);
            }
        }
    }
    float wi = gNormal.w;
    float h = gNormal.y * ((1.0 - wi) * Prof(D, bev) + wi * Prof(Di, bev));
    // soft brightness detail: average luminance over ~3x3 points, spread by the smoothing width
    float sm = clamp(gExtra.x, 1.0, 4.0);
    float l = 0.0, n = 0.0;
    [unroll] for (int y = -1; y <= 1; y++) [unroll] for (int x = -1; x <= 1; x++) {
        int2 q = p + int2(round(float2(x, y) * sc * sm));
        if (MaskAt(q, s) > 0.5) { l += Lum(SceneAt(q)); n += 1.0; }
    }
    h += gNormal.z * 7.0 * (n > 0.0 ? l / n : Lum(here));
    return h;
}

// pass 2: normals + light
float HAt(int2 p, int2 s, float fallback) { return In(p, s) && MaskAt(p, s) > 0.5 ? tHeight.Load(int3(p, 0)) : 0.0; }

// Water reflections (caustics), as rim_pass.hlsl Caustic.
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

// Snow: the nearest fighter's amount and screen x (glacier; gSnowF from atmos FighterSnow)
void NearestSnow(float px, out float amt, out float ax) {
    amt = 1.0; ax = 0.0;
    int nf = int(gSnow.y);
    float best = 1e9;
    [loop] for (int k = 0; k < 6; k++) {
        if (k >= nf) break;
        float d = abs(px - gSnowF[k].x);
        if (d < best) { best = d; amt = gSnowF[k].y; ax = gSnowF[k].x; }
    }
}
// How much a fighter pixel faces up (0..1), from the height's vertical slope (as the Sobel's middle column)
float UpAt(int2 q, int2 s, int st, float sm) {
    float g = (HAt(q + int2(0, st), s, 0.0) - HAt(q - int2(0, st), s, 0.0)) / (2.0 * sm);
    return saturate(g / sqrt(g * g + 1.0));
}

// Pass 2 is drawn twice (2026-12-21, the fighter "after image" fix):
//   mode 0 (psLight): the light as a multiplier of the target itself - blend DEST_COLOR + SRC_COLOR = target x 2 x src,
//            so src = (light) / 2. The colours come from the live target, never from the copy (tScene): a copy that
//            lagged a few frames behind painted old frames into the fighters (black "ghosts" in old poses).
//   mode 1 (psSnow): glacier snow over the lit fighters, alpha-blended (= lerp(lit, snow, a)); the snow piled just
//            outside the sprite too (alpha 1).
// The copy is still read for the bevel's part edges and brightness detail (psHeight), where a late frame only
// shifts the shading a little for that frame. Debug views 2 / 3 replace the colour (shaderfx draws them unblended).
float4 Shade(VSOut i, int mode) {
    int2 s = Size();
    int2 p = int2(i.pos.xy);
    if (i.pos.y > gExtra.y) { discard; return 0.0; }   // the Hero Clash panel stays as it is
    float sc = max(gCommon.z, 1.0);
    float sm = clamp(gExtra.x, 1.0, 4.0);   // smoothing: measure the slopes over sm texels
    int st = max(int(round(sc * sm)), 1);
    if (MaskAt(p, s) < 0.5) {
        if (mode == 0) { discard; return 0.0; }
        // Snow piled on top (TheSplitScreenGuy 2026-11-26: "have the snow on the characters increase the outline of the
        // character by a couple pixels, to make it seem like the snow is on top of them"): just outside the sprite,
        // above a snowy top edge, 1..2 sprite texels thick by column (anchored to the fighter), with a good coat only
        if (gSnow.x <= 0.001) { discard; return 0.0; }
        float amt, ax;
        NearestSnow(i.pos.x, amt, ax);
        if (amt < 0.35) { discard; return 0.0; }
        float col = floor((i.pos.x - ax) / sc);
        float hc = frac(sin(col * 7.31 + 2.7) * 43758.5453);
        float thick = (hc < 0.5 ? 1.0 : 2.0) * saturate((amt - 0.35) / 0.45 + 0.34);   // sprite texels
        int maxk = int(round(thick * sc));
        float lo = lerp(0.34, 0.2, amt), hi = lerp(0.5, 0.42, amt);
        bool pile = false;
        [loop] for (int k = 1; k <= 12; k++) {
            if (k > maxk) break;
            int2 q = p + int2(0, k);
            if (MaskAt(q, s) > 0.5) {
                pile = smoothstep(lo, hi, UpAt(q, s, st, sm)) > 0.5;
                break;
            }
        }
        if (!pile) { discard; return 0.0; }
        return float4(float3(0.86, 0.91, 0.98) * clamp(gExtra.z + 0.25, 0.75, 1.05), 1.0);
    }
    float h0 = tHeight.Load(int3(p, 0));
    // Sobel over +-sm texels; divided by sm so slopes stay per texel (heights are per texel, as in the editor)
    float tl = HAt(p + int2(-st, -st), s, h0), t = HAt(p + int2(0, -st), s, h0), tr = HAt(p + int2(st, -st), s, h0);
    float l = HAt(p + int2(-st, 0), s, h0), r = HAt(p + int2(st, 0), s, h0);
    float bl = HAt(p + int2(-st, st), s, h0), b = HAt(p + int2(0, st), s, h0), br = HAt(p + int2(st, st), s, h0);
    float gx = (tr + 2 * r + br - tl - 2 * l - bl) / (8.0 * sm);
    float gy = (bl + 2 * b + br - tl - 2 * t - tr) / (8.0 * sm);
    float3 n = normalize(float3(-gx, -gy, 1.0));
    // All the stage's lights (screen axes: x right, y down, z to the viewer). Wrap lighting: surfaces turned a
    // little away still catch some light. Each light is also measured on a flat surface facing the viewer: the
    // brightness is relative to that, so parts facing you keep the art's painted shading.
    const float wrap = 0.4;
    float amb = gExtra.z;
    float3 lightSum = 0.0;   // light reaching this pixel (colour)
    float3 caust = 0.0;      // water reflections (added on top, x the pixel's colour)
    float flatSum = 0.0;     // what the same lights give a flat front-facing surface (brightness)
    float tm = gCommon.x;
    // water patterns: relative to the stage origin (the game camera, shaderfx FillLights), in sprite texels x 4.2 (the
    // 1080p look), so they stay on the stage when the camera pans / zooms. No constant offset: scaling one would move
    // the pattern on every zoom step (2026-12-06, TheSplitScreenGuy: cave water "goes crazy when the camera moves")
    float2 wp = (i.pos.xy - gStyle.yz) * (4.2 / sc);
    int cnt = int(gCommon.w);
    const float face = Facing(p);
    float farDark = 0.0;     // facing the sun: a thin darker rim on the far side (0..1)
    [loop] for (int li = 0; li < 8; li++) {
        if (li >= cnt) break;
        float type = gLB[li].a;
        float3 col = gLB[li].rgb;
        float3 L;
        float3 L0;               // the light for the flat reference (L before the facing turn)
        float w = 1.0;
        if (type < 0.5) {                        // key: a direction (depth < 0 = from behind)
            L0 = normalize(float3(gLA[li].xy, gLA[li].w * 1.2 + 0.35));
            // Facing-aware sun (TheSplitScreenGuy idea, 2026-11-26): a side-view fighter is turned ~3/4 to us, so a sun to the side
            // they face lights their front (the light swings towards the viewer: broad soft light) and a sun at their
            // back lights only the far edge (it swings behind: the body darker, the sun-side edge lit). The flat
            // reference keeps L0, so this changes the brightness, not just the shape. a: +1 facing it, -1 back to it
            float a = clamp(face * normalize(gLA[li].xy + 1e-5).x * gStyle.w, -1.0, 1.0);
            L = normalize(float3(L0.xy, L0.z + 0.55 * a));
            farDark = max(farDark, saturate((-n.x * sign(L0.x) - 0.3) / 0.4) * max(a, 0.0) * Lum(col));
        } else if (type < 1.5) {                 // point: at a place on screen, fading out over its radius
            float2 v = gLA[li].xy - i.pos.xy;
            float d = length(v);
            float at = saturate(1.0 - d / max(gLA[li].z, 1.0));
            w = at * at;
            if (w <= 0.001) continue;
            // depth: behind (-) / in front (+) of the fighters, as far as it is away on screen
            L = normalize(float3(v / max(d, 1e-3), gLA[li].w + 0.15));  L0 = L;
        } else {                                 // floor: from below, between its x range
            float edge = max(sc * 10.0, 8.0);
            w = smoothstep(gLC[li].x - edge, gLC[li].x + edge, i.pos.x) * (1.0 - smoothstep(gLC[li].y - edge, gLC[li].y + edge, i.pos.x));
            if (w <= 0.001) continue;
            if (gLC[li].z > 0.5) {   // light off water: a moving interference pattern
                float a = sin(wp.x * 0.045 + tm * 2.1 * gLC[li].w) * sin(wp.y * 0.06 - tm * 1.7 * gLC[li].w);
                float b = sin((wp.x + wp.y) * 0.031 - tm * 2.9 * gLC[li].w);
                w *= 0.65 + 0.35 * saturate(0.5 + 0.5 * (a * 0.6 + b * 0.4));
            }
            if (gLC[li].z > 1.05)
                caust += col * Caustic(wp, tm * 0.5 * gLC[li].w, 4.2) * w * (gLC[li].z - 1.0) * 1.8;
            L = normalize(float3(0.1, 0.89, 0.26));  L0 = L;   // low from below (the lava look)
        }
        float ndl = saturate((dot(n, L) + wrap) / (1.0 + wrap));
        float nd0 = saturate((L0.z + wrap) / (1.0 + wrap));
        lightSum += col * ndl * w;
        flatSum += Lum(col) * nd0 * w;
    }
    float ref = amb + flatSum;
    float lumHere = amb + Lum(lightSum);
    float bright = clamp(lumHere / max(ref, 1e-3), 0.78, 1.9);   // colourless brightness change
    // colour: the lights' colour on the lit side, the ambient colour on the darker side (never per-channel
    // darkening, which turned yellow boots brown)
    float litAmt = saturate((lumHere - ref) / max(ref, 1e-3) * 2.5);
    float shadeAmt = saturate((ref - lumHere) / max(ref, 1e-3) * 2.5);
    float3 lightTint = lightSum / max(Lum(lightSum), 1e-3);
    float3 ambTint = gAmbient.rgb / max(Lum(gAmbient.rgb), 1e-3);
    float3 f = bright * lerp(float3(1, 1, 1), lerp(float3(1, 1, 1), lightTint, 0.55) * 1.1, litAmt);
    f *= lerp(float3(1, 1, 1), lerp(float3(1, 1, 1), ambTint, 0.5), shadeAmt);
    if (mode == 0) {
        if (gCommon.y > 1.5 && gCommon.y < 2.5) return float4(n * 0.5 + 0.5, 1.0);   // debug 2: the normals
        if (gCommon.y > 2.5 && gCommon.y < 3.5) return float4(h0 / (gNormal.x * 2.0 + 7.0).xxx, 1.0);   // debug 3: the height
        return float4(saturate((f + caust) * 0.5), 1.0);   // x 2 x target in the blend (up to 2x brighter)
    }
    float snowA = 0.0;
    float3 snowCol = 0.0;
    // Snow (glacier; TheSplitScreenGuy 2026-11-26: "snow, but using the normal map to add it to the pixels facing upward"):
    // parts whose normal points up (screen y is down: -n.y) - tops of heads, shoulders, brims, forearms - turn a
    // lit, slightly blue white. Snapped to three levels so it reads as pixel art, not a smooth gradient.
    if (gSnow.x > 0.001) {
        // the nearest fighter's snow amount (it flies off in a hyper and builds back up) and its screen x (the
        // drips' columns are anchored to it, so they move with the fighter)
        float amt, ax;
        NearestSnow(i.pos.x, amt, ax);
        if (amt > 0.02) {
            float up = saturate(-n.y);
            // building up: only the most upward parts at first, the caps grow as it settles
            // (full: 0.2..0.42 - the bevel's slopes stay under ~0.5 even at a top edge)
            float lo = lerp(0.34, 0.2, amt), hi = lerp(0.5, 0.42, amt);
            float a = smoothstep(lo, hi, up);
            // drips (TheSplitScreenGuy: "add some noise to the snow, so that it kinda tracks downward on their sprites"): in about
            // half the sprite-texel columns the snow runs down 2..12 texels from a cap, thinning out
            float col = floor((i.pos.x - ax) / sc);
            float hc = frac(sin(col * 12.9898 + 4.1) * 43758.5453);
            // (v2: about 1 column in 3, 2..8 texels - v1's half the columns, up to 12, covered Cable in streaks)
            float len = hc > 0.68 ? (2.0 + 6.0 * (hc - 0.68) / 0.32) * (0.4 + 0.6 * amt) : 0.0;
            float drip = 0.0;
            // (not when Hero Clash zooms out - TheSplitScreenGuy: "in a 6 player hero clash, the snow streaks that trail down on
            // the characters look a little too thin": one sprite texel that small reads as a hairline)
            if (len > 0.5 && a < 0.99 && gSnow.z < 1.3) {
                [loop] for (int k = 1; k <= 8; k++) {
                    if (float(k) > len) break;
                    int2 q = p - int2(0, int(round(k * sc)));
                    if (MaskAt(q, s) < 0.5) break;   // the sprite ends above: nothing to run down from
                    float g = (HAt(q + int2(0, st), s, 0.0) - HAt(q - int2(0, st), s, 0.0)) / (2.0 * sm);
                    float uq = saturate(g / sqrt(g * g + 1.0));
                    if (smoothstep(lo, hi, uq) > 0.5) { drip = 1.0 - float(k - 1) / len; break; }
                }
            }
            a = max(a, drip * 0.7) * gSnow.x * sqrt(amt);
            a = floor(a * 3.0 + 0.35) / 3.0;   // 0, 1/3, 2/3, 1
            snowCol = saturate(float3(0.88, 0.93, 1.0) * clamp(bright, 0.8, 1.25));
            snowA = a;
        }
    }
    if (snowA <= 0.001) { discard; return 0.0; }
    return float4(snowCol, snowA);
}

float4 psLight(VSOut i) : SV_Target { return Shade(i, 0); }
float4 psSnow(VSOut i) : SV_Target { return Shade(i, 1); }
