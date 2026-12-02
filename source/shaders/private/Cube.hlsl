// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

// Hello Cube HLSL shader compiled through `gp::shaderc` (`shaderc/dxc` -> `shaderc/vulkan` GPVS v1).
// Loose globals pack into `$Globals` at binding 0 (set 0) matching `OrbitGlobals` byte-for-byte (`-Zpc`).

float4x4 uMVP;
float4x4 uModel;
float4 uLightPosAndIntensity;
float4 uCameraPosAndMode;

struct VSInput
{
    float3 inPosition : POSITION;
    float3 inColor    : COLOR0;
    float3 inNormal   : NORMAL;
};

struct VSOutput
{
    float4 position              : SV_Position;
    float3 color                 : COLOR0;
    float3 worldPos              : TEXCOORD0;
    float3 worldNormal           : TEXCOORD1;
    float4 lightPosAndIntensity  : TEXCOORD2;
    float4 cameraPosAndMode      : TEXCOORD3;
};

VSOutput mainVS(VSInput input)
{
    VSOutput output;
    const float4 worldPos = mul(uModel, float4(input.inPosition, 1.0f));
    output.position = mul(uMVP, float4(input.inPosition, 1.0f));
    output.color = input.inColor;
    output.worldPos = worldPos.xyz;
    output.worldNormal = mul((float3x3)uModel, input.inNormal);
    output.lightPosAndIntensity = uLightPosAndIntensity;
    output.cameraPosAndMode = uCameraPosAndMode;
    return output;
}

float4 mainPS(VSOutput input) : SV_Target0
{
    if (input.cameraPosAndMode.w > 0.5f)
    {
        const float3 wireColor = lerp(input.color, float3(0.90f, 0.96f, 1.0f), 0.45f);
        return float4(wireColor, 1.0f);
    }

    const float3 N = normalize(input.worldNormal);
    const float3 toLight = input.lightPosAndIntensity.xyz - input.worldPos;
    const float dist = length(toLight);
    const float3 L = toLight / max(dist, 0.0001f);
    const float3 V = normalize(input.cameraPosAndMode.xyz - input.worldPos);
    const float3 H = normalize(L + V);

    const float attenuation = input.lightPosAndIntensity.w / (1.0f + 0.10f * dist * dist);
    const float nDotL = max(dot(N, L), 0.0f);
    const float spec = pow(max(dot(N, H), 0.0f), 48.0f) * 0.55f;

    const float3 hemiAmbient = lerp(float3(0.06f, 0.07f, 0.12f), float3(0.18f, 0.22f, 0.30f), N.y * 0.5f + 0.5f);
    const float fresnel = pow(1.0f - max(dot(N, V), 0.0f), 3.0f);
    const float3 rim = float3(0.35f, 0.65f, 1.0f) * fresnel * 0.28f;

    float3 lit =
        input.color * (hemiAmbient + nDotL * attenuation) + float3(1.0f, 0.96f, 0.88f) * spec * attenuation + rim;

    // Subtle depth-based atmospheric perspective.
    const float depthFactor = clamp((input.position.z - 0.85f) * 4.0f, 0.0f, 0.35f);
    lit = lerp(lit, float3(0.05f, 0.07f, 0.11f), depthFactor);

    // Soft Reinhard tone mapping.
    lit = lit / (lit + float3(1.0f, 1.0f, 1.0f));
    return float4(lit, 1.0f);
}
