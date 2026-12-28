// シェル法 (Shell Texturing) によるファーシェーダー
//
// 同じメッシュを法線方向に少しずつ膨らませながら何十層も重ねて描き、
// 各層で「毛の断面」だけを残してほかを捨てることで、毛が生えているように見せる。
// 層はインスタンシングで描くので、SV_InstanceID がそのまま層番号になる。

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
    float Density;          // UV 1.0 あたりの毛の本数 (整数)
    float3 AngularVelocity; // 遅れて追従する角速度。毛のなびきに使う
    float WindStrength;
    uint ShellCount;
    float3 Padding;
};

struct VSInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float3 uv : TEXCOORD; // xy: 毛を植える格子の座標, z: 面の番号
};

struct PSInput
{
    float4 position : SV_POSITION;
    float3 worldPos : WORLDPOS;
    float3 normal : NORMAL;
    float3 tangent : TANGENT; // 毛の伸びる向き
    float3 uv : TEXCOORD0;
    float2 noise : TEXCOORD1; // x: 毛の長さのムラ, y: 毛色の模様
    float height : TEXCOORD2; // 0 = 根元, 1 = 毛先
};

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
    p += 64.0; // 負の座標を避ける
    uint3 i = uint3(floor(p));
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);

    float3 x00 = lerp(Hash3(i + uint3(0, 0, 0)), Hash3(i + uint3(1, 0, 0)), f.x);
    float3 x10 = lerp(Hash3(i + uint3(0, 1, 0)), Hash3(i + uint3(1, 1, 0)), f.x);
    float3 x01 = lerp(Hash3(i + uint3(0, 0, 1)), Hash3(i + uint3(1, 0, 1)), f.x);
    float3 x11 = lerp(Hash3(i + uint3(0, 1, 1)), Hash3(i + uint3(1, 1, 1)), f.x);
    return lerp(lerp(x00, x10, f.y), lerp(x01, x11, f.y), f.z);
}

// ---------------------------------------------------------------- 頂点シェーダー

PSInput VSMain(VSInput input, uint shell : SV_InstanceID)
{
    float h = shell / float(ShellCount - 1);

    float3 basePos = mul(float4(input.position, 1.0), World).xyz;
    float3 normal = normalize(mul(input.normal, (float3x3)World));

    // --- 毛を曲げる力をまとめる ---
    // 毛並みの乱れ: モデル空間のノイズなので物体と一緒に回る
    float3 comb = (Noise3(input.position * 3.5) - 0.5) * 1.1;
    float3 force = mul(comb, (float3x3)World);

    force += Gravity;

    // 風: 位置によって位相をずらし、波が渡っていくように見せる
    float3 windDir = normalize(float3(1.0, 0.15, 0.35));
    float wave = sin(Time * 2.3 - dot(basePos, windDir) * 3.0)
               + 0.5 * sin(Time * 5.1 + basePos.y * 5.0);
    force += windDir * WindStrength * (0.6 + 0.4 * wave);

    // 慣性: 表面が動く向きと逆に毛が流れる
    force -= cross(AngularVelocity, basePos) * 0.22;

    // 力が 1 以上になると毛が表面の内側へ折れ込むので制限する
    float magnitude = length(force);
    force *= min(1.0, 0.9 / max(magnitude, 1e-4));

    // 根元は法線方向、毛先ほど力の方向へ曲がる
    float3 direction = normalize(normal + force * h);

    PSInput output;
    output.worldPos = basePos + direction * (h * FurLength);
    output.position = mul(float4(output.worldPos, 1.0), ViewProj);
    output.normal = normal;
    output.tangent = normalize(normal + force * (2.0 * h));
    output.uv = float3(input.uv.xy * Density, input.uv.z);
    output.noise.x = Noise3(input.position * 4.0 + 17.0).x;
    output.noise.y = Noise3(input.position * 2.6 + 31.0).y;
    output.height = h;
    return output;
}

// ---------------------------------------------------------------- ピクセルシェーダー

float4 PSMain(PSInput input) : SV_TARGET
{
    float h = input.height;

    // 格子の 1 マスに 1 本ずつ毛を植える
    float2 cell = floor(input.uv.xy);
    float2 local = input.uv.xy - cell;
    float3 random = Hash3(uint3(uint2(cell), uint(input.uv.z + 0.5)));

    // 毛ごとの長さ。h がこれを超えた層には断面が存在しない
    float hairLength = lerp(0.55, 1.0, random.z) * lerp(0.6, 1.0, input.noise.x);

    // 断面の半径: 毛先に向かって細くする
    const float rootRadius = 0.42;
    float taper = 1.0 - h / hairLength;
    float radius = rootRadius * sqrt(saturate(taper));

    // 毛の中心はマスからはみ出さない範囲でランダムにずらす
    float2 center = 0.5 + (random.xy - 0.5) * 0.5;
    float distanceToHair = length(local - center);

    // 1 ピクセル幅で縁をぼかし、Alpha to Coverage で MSAA のサンプルに割り振る
    float2 pixel = fwidth(input.uv.xy);
    float pixelWidth = max(max(pixel.x, pixel.y), 1e-4);
    float alpha = saturate((radius - distanceToHair) / pixelWidth + 0.5);
    alpha *= taper > 0.0;

    // 一番内側の層は地肌として隙間なく塗る
    if (h <= 0.0)
        alpha = 1.0;

    clip(alpha - 0.1);

    // --- 毛色 ---
    float patches = smoothstep(0.47, 0.55, input.noise.y + (random.x - 0.5) * 0.06);
    float3 rootColor = lerp(float3(0.20, 0.065, 0.018), float3(0.42, 0.27, 0.15), patches);
    float3 tipColor = lerp(float3(0.85, 0.36, 0.09), float3(0.95, 0.86, 0.70), patches);
    float along = saturate(h / hairLength);
    float3 albedo = lerp(rootColor, tipColor, along) * lerp(0.75, 1.15, random.y);

    // --- ライティング (Kajiya-Kay) ---
    // 毛は細い円柱なので、法線ではなく接線と光のなす角で明るさを決める
    float3 T = normalize(input.tangent);
    float3 N = normalize(input.normal);
    float3 V = normalize(CameraPos - input.worldPos);
    float3 H = normalize(LightDir + V);

    float TdotL = dot(T, LightDir);
    float TdotH = dot(T, H);
    float wrap = saturate(dot(N, LightDir) * 0.6 + 0.4); // 物体自身の陰
    float diffuse = sqrt(saturate(1.0 - TdotL * TdotL)) * 0.55 + 0.45;
    float specular = pow(sqrt(saturate(1.0 - TdotH * TdotH)), 48.0);

    // 根元ほど周りの毛に光を遮られて暗い
    float occlusion = lerp(0.12, 1.0, pow(h, 0.9));

    // 逆光で輪郭の毛先が透ける感じ
    float rim = pow(1.0 - saturate(dot(N, V)), 3.0) * h;

    float3 ambient = lerp(float3(0.14, 0.12, 0.12), float3(0.30, 0.36, 0.46), N.y * 0.5 + 0.5);
    float3 sun = float3(1.55, 1.45, 1.30);

    float3 color = albedo * (ambient + sun * wrap * diffuse);
    color += sun * specular * wrap * 0.10 * along;
    color += albedo * rim * 0.6;
    color *= occlusion;

    // トーンマップとガンマ補正
    color = 1.0 - exp(-color * 1.4);
    return float4(pow(color, 1.0 / 2.2), alpha);
}
