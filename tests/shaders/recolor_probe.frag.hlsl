// A custom stage that paints a solid color and keeps the alpha of what it reads (sprite_region_custom_test). On
// a sprite, sampleSource(uv) reads the sprite's own art, so the output is (paintR, paintG, paintB) over the
// art's silhouette; as a lens it reads the scene beneath, so the output is the paint over the lens. Float
// parameters only, so the stage has a sprite variant and a lens variant. Each channel is a value from 0 to 1.

cbuffer Params : register(b1, space3) {
    float paintR;
    float paintG;
    float paintB;
};

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return float4(paintR, paintG, paintB, sampleSource(uv).a);
}
