// Sprite-history vertex shader (instanced quads; projective transform) — the vertex stage of the pass that writes
// a sprite's retained value into the sprite-history store.
//
// The body is sprite.vert's: each sprite is one instance, six SV_VertexID values trace the two triangles of a unit
// quad, and the per-sprite record is read from a storage buffer by SV_InstanceID. The records it draws are copies
// of a sprite's art record re-expressed for the store (retropp::spriteAtlasInstance), so the quad lands on the
// sprite's rect at viewport resolution. Their last two words (GpuSprite::fxPad0 / fxPad1) carry the rect's offset —
// viewport position + offset = store position — as signed integers, which this stage passes to the fragment.
//
// SDL_GPU HLSL conventions: the vertex stage's one read-only storage buffer at t0 space0 (no uniform).
//   - t0 space0 : sprite records (ByteAddressBuffer of packed 128-byte GpuSprite records; byte address =
//                 SV_InstanceID * 128 — byte addressing, for the D3D12 StructureByteStride reason sprite.vert
//                 describes).

// Mirrors retropp::GpuSprite (128 bytes); see sprite.vert for every lane. fx = (fxOffset, fxCount, offsetX,
// offsetY), the last two the rect offset's bits.
struct GpuSprite {
    float4 row0;
    float4 row1;
    float4 row2;
    float4 inv0;
    float4 inv1;
    float4 inv2;
    uint4  attr;
    uint4  fx;
};

ByteAddressBuffer uSprites : register(t0, space0);

struct Output {
    float2 spriteUV   : TEXCOORD0;                  // [0,1] within-sprite, interpolated (perspective-correct)
    nointerpolation uint tile         : TEXCOORD1;
    nointerpolation uint atlasPalette : TEXCOORD2;  // atlas (low 16) | palette flat offset (high 16)
    nointerpolation uint flags        : TEXCOORD3;
    nointerpolation uint size         : TEXCOORD4;  // packed (width<<16)|height, pixels
    nointerpolation float3 inv0 : TEXCOORD5;        // store→unit inverse row 0 (m00,m01,m02)
    nointerpolation float3 inv1 : TEXCOORD6;        //   row 1 (m10,m11,m12)
    nointerpolation float3 inv2 : TEXCOORD7;        //   row 2 (m20,m21,m22) — perspective terms
    nointerpolation float  spriteAlpha : TEXCOORD8; // per-sprite alpha (row0.w)
    nointerpolation uint   fxOffset    : TEXCOORD9;  // first sprite-effect record index (fx.x)
    nointerpolation uint   fxCount     : TEXCOORD10; // sprite-effect record count (fx.y)
    nointerpolation int2   rectOffset  : TEXCOORD11; // viewport position + rectOffset = store position
    float4 pos        : SV_Position;
};

Output main(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID) {
    // Two triangles of a unit quad: {(0,0),(1,0),(0,1)} and {(0,1),(1,0),(1,1)}.
    const float2 corners[6] = {
        float2(0.0f, 0.0f), float2(1.0f, 0.0f), float2(0.0f, 1.0f),
        float2(0.0f, 1.0f), float2(1.0f, 0.0f), float2(1.0f, 1.0f),
    };
    float2 corner = corners[vertexID];

    uint base = instanceID * 128u;
    GpuSprite s;
    s.row0 = asfloat(uSprites.Load4(base + 0u));
    s.row1 = asfloat(uSprites.Load4(base + 16u));
    s.row2 = asfloat(uSprites.Load4(base + 32u));
    s.inv0 = asfloat(uSprites.Load4(base + 48u));
    s.inv1 = asfloat(uSprites.Load4(base + 64u));
    s.inv2 = asfloat(uSprites.Load4(base + 80u));
    s.attr = uSprites.Load4(base + 96u);
    s.fx   = uSprites.Load4(base + 112u);

    // clip = H · (corner, 1), the real homogeneous w kept so the GPU perspective-divides.
    float3 c = float3(corner, 1.0f);
    float cx = dot(s.row0.xyz, c);
    float cy = dot(s.row1.xyz, c);
    float cw = dot(s.row2.xyz, c);

    Output output;
    output.pos          = float4(cx, cy, 0.0f, cw);
    output.spriteUV     = corner;
    output.tile         = s.attr.x;
    output.atlasPalette = s.attr.y;
    output.flags        = s.attr.z;
    output.size         = s.attr.w;
    output.inv0         = s.inv0.xyz;
    output.inv1         = s.inv1.xyz;
    output.inv2         = s.inv2.xyz;
    output.spriteAlpha  = s.row0.w;
    output.fxOffset     = s.fx.x;
    output.fxCount      = s.fx.y;
    output.rectOffset   = asint(s.fx.zw);
    return output;
}
