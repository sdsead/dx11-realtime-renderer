cbuffer TemporalGeometryConstants : register(b7) {
    float4x4 current_jittered;
    float4x4 current_unjittered;
    float4x4 previous_unjittered;
    float4x4 current_view;
    float4x4 previous_view;
    float4 geometry_options;
};

Texture2D<float4> alpha_texture : register(t4);
SamplerState alpha_sampler : register(s1);
struct Input {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
};

struct Vertex {
    float4 position : SV_POSITION;
    float4 current_clip : TEXCOORD0;
    float4 previous_clip : TEXCOORD1;
    float2 depth : TEXCOORD2;
    float2 uv : TEXCOORD3;
};

Vertex GeometryVS(Input input) {
    Vertex output;
    float4 p = float4(input.position + input.normal * geometry_options.z, 1);
    output.position = mul(p, current_jittered);
    output.current_clip = mul(p, current_unjittered);
    output.previous_clip = mul(p, previous_unjittered);
    output.depth = float2(mul(p, current_view).z, mul(p, previous_view).z);
    output.uv = input.uv;
    return output;
}

struct Targets {
    float4 motion : SV_TARGET0;
    float2 guide : SV_TARGET1;
};

Targets GeometryPS(Vertex input) {
    if (geometry_options.x > .5) {
        clip(alpha_texture.Sample(alpha_sampler, input.uv).a - geometry_options.y);
    }

    float2 current = input.current_clip.xy / input.current_clip.w * float2(.5, -.5) + .5;
    bool valid = input.previous_clip.w > 1e-5 && input.depth.y > 0;
    float2 previous = valid ? input.previous_clip.xy / input.previous_clip.w * float2(.5, -.5) + .5 : current;
    Targets output;
    output.motion = float4(current - previous, input.depth.y, valid ? 1 : 0);
    output.guide = float2(input.depth.x, geometry_options.w);
    return output;
}
