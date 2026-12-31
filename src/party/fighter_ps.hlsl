// Replacements for MvC2's two sprite pixel shaders (captured by the early loader, src\early):
//   main    <- early_ps_E5BE275E: direct-colour sprites ("tBaseMap", cbuffer CBROPTest)
//   mainPal <- early_ps_4AE8D037: paletted sprites, i.e. the fighters (index = tBaseMap.x, colour = tTestMap at
//              (index, 0))
// Inputs (sprite VS early_vs_2834EEF0): TEXCOORD0 = vertex colour, TEXCOORD1 = offset colour (all 4 parts),
// TEXCOORD2.xy = uv. Every draw that used those shaders uses these instead (shaderfx.cpp); target 0 comes out
// exactly as the game's.
//
// Target 1 = the fighter mask (shaderfx binds a screen-sized texture there during sprite draws): 1 where a
// fighter pixel was drawn, 0 where any other sprite covers it (so a hit spark or the HUD over a fighter isn't
// lit). Fighter tiles are marked by atmos.cpp's command rewrite: offset colour alpha = 0xA5 (the game's
// shaders never read it). The lighting itself is done afterwards in screen space (rim_pass.hlsl): each tile is
// its own small texture, so a shader drawing one tile can't see the sprite's edges in the next tile (seams).
//
// Built with fxc at build time (build.ps1) into fighter_ps.h / fighter_pal_ps.h; on the PC the DLL also
// recompiles this file live when it changes (shaderfx.cpp HotReload).

cbuffer CBROPTest : register(b0) {
    float fAlphaRef;
    float fStencilRef;
    float fDepthBias;
    float fAlphaToCoverageScale;
    float fGlobalTransparency;
};
cbuffer PartyLight : register(b5) {   // (layout: rim_pass.hlsl; only the debug view is read here)
    float4 gCommon;     // x = time (s), y = debug view, z = sprite texel px, w = number of lights
};
SamplerState SSJackShader : register(s0);
Texture2D tBaseMap : register(t0);
Texture2D tTestMap : register(t1);
SamplerState SSPal : register(s1);

struct PSIn {
    float4 pos : SV_Position;
    float4 col : TEXCOORD0;
    float4 ofs : TEXCOORD1;
    float4 uv  : TEXCOORD2;
};
struct PSOut {
    float4 c    : SV_Target0;
    float4 mask : SV_Target1;
};

cbuffer PartyFx : register(b6) {   // effect-colour rows of this frame's mixed tiles (atmos FxRow, shaderfx SetFxRows)
    uint4 gFxRows[8];              // row r = gFxRows[r >> 2][r & 3]: bit c = colour c is an effect colour
    float4 gBossAt;                // Boss Clash: the boss's feet (target px), one sprite texel (px)
    float4 gBossFx;                // x = armor 0..1, w = flash 0..1 (y, z: unused)
    float4 gBossT;                 // x = time (s), yzw = the armor's colour
};

// Boss Clash (2026-12-30): the super armor on the boss's sprite, drawn in its own texels so it moves and grows with it.
// Only mainPalBoss has it: in the shader of every sprite it cost the Steam Deck its 60 fps (2026-12-31).
// Armor up: a light sheen in the armor's colour (blue, or the skin's own), a glint that sweeps across every 2.6 s and a few small sparkles.
float2 Rnd2(float2 p) { p = float2(dot(p, float2(127.1, 311.7)), dot(p, float2(269.5, 183.3))); return frac(sin(p) * 43758.5453); }
float3 BossGlass(float3 c, float2 pos) {
    float2 p = floor((pos - gBossAt.xy) / gBossAt.zw);   // y down, the body is about -115..0
    float t = gBossT.x;
    float3 ac = gBossT.yzw;
    float lum = dot(c, float3(0.30, 0.59, 0.11));
    if (gBossFx.x > 0.0) {
        float a = gBossFx.x;
        c += ac * 0.22 * a * (0.5 + 0.7 * lum);
        float d = (p.x * 0.6 - p.y) - (frac(t / 2.6) * 420.0 - 70.0);
        float band = saturate(1.0 - abs(d) / 11.0) * 0.75 + saturate(1.0 - abs(d + 20.0) / 3.0) * 0.45;
        c += lerp(ac, 1.0, 0.45) * band * a;
        float2 cell = floor(p / 18.0), r = Rnd2(cell);
        float2 q = p - (cell * 18.0 + 4.0 + floor(r * 10.0));
        float on = saturate(sin(t * 2.2 + r.x * 6.283 + r.y * 17.0) * 14.0 - 13.0);
        float star = saturate(1.0 - (abs(q.x) + abs(q.y) * 4.0) / 5.0) + saturate(1.0 - (abs(q.y) + abs(q.x) * 4.0) / 5.0);
        c += star * on * a * lerp(ac, 1.0, 0.85);
    }
    return c + gBossFx.w * lerp(ac, 1.0, 0.35);
}

// 0xA5 = a fighter facing left, 0xA6 = facing right (atmos.cpp, record +0x282) -> mask g (facing-aware sun light).
// 0x40..0x7F = a mixed tile (a fighter palette with effect colours, fxcolors.h): row = (marker - 0x40) / 2, bit 0 =
// facing right; its pixels in the row's effect colours are not fighter (they glow as effects), the rest are.
uint MarkOf(PSIn i) { return uint(i.ofs.w * 255.0 + 0.5); }
bool Mixed(uint mk) { return mk >= 0x40 && mk < 0x80; }
bool FxColour(uint mk, int cidx) {
    if (cidx < 0) return false;
    uint row = (mk - 0x40) >> 1;
    uint4 q = gFxRows[row >> 2];
    uint bits = (row & 3) == 0 ? q.x : (row & 3) == 1 ? q.y : (row & 3) == 2 ? q.z : q.w;
    return ((bits >> uint(cidx)) & 1) != 0;
}

PSOut Finish(PSIn i, float4 t, int cidx, bool glass) {   // glass: a constant, so the other shaders carry none of it
    float a = t.a * i.col.a;
    if (fAlphaRef >= a) discard;
    PSOut o;
    o.c = float4(t.rgb * i.col.rgb + i.ofs.rgb, a);
    uint mk = MarkOf(i);
    // the boss (atmos.cpp): 0xB0 + facing right + 2 x lit, 0x80..0x9F = a mixed tile (as 0x40..0x5F)
    bool plain = false;
    if ((mk >= 0xB0 && mk <= 0xB3) || (mk >= 0x80 && mk <= 0x9F)) {
        bool fx = false;
        if (mk < 0xA0) { mk -= 0x40; fx = FxColour(mk, cidx); }
        else { plain = mk < 0xB2; mk = (mk & 1) != 0 ? 0xA6 : 0xA5; }
        if (glass && !fx) o.c.rgb = BossGlass(o.c.rgb, i.pos.xy);
    }
    bool right;
    bool m;
    if (Mixed(mk)) { right = (mk & 1) != 0; m = !FxColour(mk, cidx); }
    else { m = mk == 0xA5 || mk == 0xA6; right = mk == 0xA6; }
    if (plain) m = false;
    // debug 1: marked pixels magenta (facing right) / cyan (facing left)
    if (m && gCommon.y > 0.5 && gCommon.y < 1.5) o.c = right ? float4(1.0, 0.0, 1.0, a) : float4(0.0, 1.0, 1.0, a);
    o.mask = float4(m ? 1.0 : 0.0, m && right ? 1.0 : 0.0, 0.0, a);   // blended like target 0 (alpha) -> covered = 0
    return o;
}

PSOut main(PSIn i) {
    return Finish(i, tBaseMap.Sample(SSJackShader, i.uv.xy), -1, false);
}

PSOut Pal(PSIn i, bool glass) {
    float idx = tBaseMap.Sample(SSJackShader, i.uv.xy).x;
    // the pixel's colour number 0..15 (4bpp tiles; also right if the index carries the palette in its high bits)
    int cidx = int(uint(idx * 255.0 + 0.5) & 15);
    return Finish(i, tTestMap.Sample(SSPal, float2(idx, 0.0)), cidx, glass);
}
PSOut mainPal(PSIn i) { return Pal(i, false); }
PSOut mainPalBoss(PSIn i) { return Pal(i, true); }   // Boss Clash while the armor shows (shaderfx.cpp SwapIn)
