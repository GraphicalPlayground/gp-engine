// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Unlit-ish glTF mesh shader compiled through `gp::shaderc` (`shaderc/dxc` -> `shaderc/vulkan` GPVS v1).
// Vertex-stage loose globals pack into `$Globals` matching `MeshGlobals` byte-for-byte (`-Zpc`). The pixel stage owns
// no globals: material constants ride in flat interpolants, so its descriptor set holds only the texture (slot 0) and
// the sampler (slot 1), mirroring the ImGui pixel layout.

float4x4 uMVP;
float4x4 uModel;
float4 uBaseColorFactor;
float4 uCameraPosAndAlphaCutoff;

[[vk::binding(0)]] Texture2D gBaseColorTexture;
[[vk::binding(1)]] SamplerState gBaseColorSampler;

struct VSInput
{
    float3 inPosition : POSITION;
    float3 inNormal   : NORMAL;
    float2 inUV       : TEXCOORD0;
};

struct VSOutput
{
    float4 position                                  : SV_Position;
    float3 worldPos                                  : TEXCOORD0;
    float3 worldNormal                               : TEXCOORD1;
    float2 uv                                        : TEXCOORD2;
    nointerpolation float4 baseColorFactor           : TEXCOORD3;
    nointerpolation float4 cameraPosAndAlphaCutoff   : TEXCOORD4;
};

VSOutput mainVS(VSInput input)
{
    VSOutput output;
    output.position = mul(uMVP, float4(input.inPosition, 1.0f));
    output.worldPos = mul(uModel, float4(input.inPosition, 1.0f)).xyz;
    // Model matrix (not its inverse-transpose): exact for the uniform scales glTF sample assets use.
    output.worldNormal = mul((float3x3)uModel, input.inNormal);
    output.uv = input.inUV;
    output.baseColorFactor = uBaseColorFactor;
    output.cameraPosAndAlphaCutoff = uCameraPosAndAlphaCutoff;
    return output;
}

float4 mainPS(VSOutput input) : SV_Target0
{
    const float4 baseColor = gBaseColorTexture.Sample(gBaseColorSampler, input.uv) * input.baseColorFactor;
    clip(baseColor.a - input.cameraPosAndAlphaCutoff.w);

    // Missing normals arrive as zero: fall back to pure ambient instead of normalizing a null vector.
    const float normalLength = length(input.worldNormal);
    const float3 N = (normalLength > 0.0001f) ? input.worldNormal / normalLength : float3(0.0f, 1.0f, 0.0f);
    const float3 V = normalize(input.cameraPosAndAlphaCutoff.xyz - input.worldPos);

    // Fixed sun + camera headlight + hemisphere ambient: enough to read shape until real PBR lighting lands.
    const float3 sunDir = normalize(float3(0.35f, 0.85f, 0.40f));
    const float sun = max(dot(N, sunDir), 0.0f) * 0.75f;
    const float headlight = abs(dot(N, V)) * 0.35f;
    const float3 ambient = lerp(float3(0.10f, 0.10f, 0.12f), float3(0.25f, 0.27f, 0.32f), N.y * 0.5f + 0.5f);

    const float3 lit = baseColor.rgb * (ambient + sun + headlight);
    return float4(lit, 1.0f);
}
