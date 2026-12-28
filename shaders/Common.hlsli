// Fur.hlsl と Ground.hlsl で共有する定数バッファとノイズ

static const uint MaxJoints = 32;

// C++ 側の FurConstants (FurRenderer.h) と並びを一致させること
cbuffer FurConstants : register(b0)
{
    float4x4 World;
    float4x4 ViewProj;
    float3 CameraPos;
    float Time;
    float3 LightDir;        // 表面から光源へ向かう方向 (正規化済み)
    float FurLength;
    float3 Gravity;
    float Density;          // 長さ 1.0 あたりの毛の本数
    float3 AngularVelocity; // 遅れて追従する角速度。毛のなびきに使う
    float WindStrength;
    uint ShellCount;
    uint UseTexture;        // 0 なら模様を計算で作る
    float GroundHeight;     // 地面の高さ (Y)
    float TravelDistance;   // キツネが歩いた距離
    float4x4 Joints[MaxJoints]; // 静止形状から現在の姿勢へ動かす行列
    float4x4 JointLags[MaxJoints]; // 毛が追いかけている姿勢と、現在の姿勢の差
};

Texture2D<float4> BaseColorTexture : register(t0);
SamplerState LinearSampler : register(s0);

// ---------------------------------------------------------------- ノイズ

// PCG3D ハッシュ: 整数座標から 0..1 の乱数を 3 つ作る
float3 Hash3(uint3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return float3(v & 0xffffu) / 65535.0;
}

// なめらかな 3D バリューノイズ (3 成分)
float3 Noise3(float3 p)
{
    uint3 i = uint3(int3(floor(p))); // int を経由すると負の座標も正しく扱える
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);

    float3 x00 = lerp(Hash3(i + uint3(0, 0, 0)), Hash3(i + uint3(1, 0, 0)), f.x);
    float3 x10 = lerp(Hash3(i + uint3(0, 1, 0)), Hash3(i + uint3(1, 1, 0)), f.x);
    float3 x01 = lerp(Hash3(i + uint3(0, 0, 1)), Hash3(i + uint3(1, 0, 1)), f.x);
    float3 x11 = lerp(Hash3(i + uint3(0, 1, 1)), Hash3(i + uint3(1, 1, 1)), f.x);
    return lerp(lerp(x00, x10, f.y), lerp(x01, x11, f.y), f.z);
}
