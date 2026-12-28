// 地面と、その上に落ちる影の色
//
// キツネは原点に置いたまま、地面の模様を後ろへ流すことで前進を表す。

#include "Common.hlsli"

struct PSInput
{
    float4 position : SV_POSITION;
    float3 worldPos : WORLDPOS;
};

// 頂点バッファを使わず、頂点番号から大きな四角形を作る
PSInput VSMain(uint vertex : SV_VertexID)
{
    const float halfSize = 16.0;
    float2 corner = float2(vertex & 1, vertex >> 1) * 2.0 - 1.0;

    PSInput output;
    output.worldPos = float3(corner.x * halfSize, GroundHeight, corner.y * halfSize);
    output.position = mul(float4(output.worldPos, 1.0), ViewProj);
    return output;
}

// 1 ピクセルより細かくなった模様は、ちらつかないように平均値 (0.5) へ近づける
float GroundNoise(float2 p, float frequency)
{
    p *= frequency;
    float2 pixel = fwidth(p);
    float fade = saturate(1.5 - max(pixel.x, pixel.y) * 2.0);
    return lerp(0.5, Noise3(float3(p.x, 0.0, p.y)).x, fade);
}

float4 PSMain(PSInput input) : SV_TARGET
{
    // キツネは -Z へ進むので、模様の座標も同じだけ -Z へずらす
    float2 p = input.worldPos.xz + float2(0.0, -TravelDistance);

    float large = GroundNoise(p, 0.9);
    float medium = GroundNoise(p, 4.0);
    float fine = GroundNoise(p, 22.0);

    float3 grass = lerp(float3(0.20, 0.27, 0.13), float3(0.33, 0.38, 0.19), medium);
    float3 soil = lerp(float3(0.28, 0.23, 0.17), float3(0.40, 0.34, 0.25), medium);
    float3 color = lerp(grass, soil, smoothstep(0.45, 0.62, large * 0.75 + medium * 0.25));
    color *= lerp(0.72, 1.28, fine);

    // 遠くは背景色 (FurRenderer.cpp の kClearColor) へ溶け込ませる
    float fog = smoothstep(3.5, 14.0, length(input.worldPos.xz));
    return float4(lerp(color, float3(0.16, 0.19, 0.24), fog), 1.0);
}

// 影のブレンド: 下の色にこの値を掛ける
float4 PSShadow() : SV_TARGET
{
    return float4(0.45, 0.47, 0.55, 1.0);
}
