#pragma once

#include "GlbLoader.h"

#include <DirectXMath.h>
#include <array>
#include <cstdint>
#include <vector>

struct Vertex
{
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 normal;
    DirectX::XMFLOAT2 uv;
    DirectX::XMFLOAT3 comb; // 毛並みの向きと強さ (モデル空間)
    float furLength;        // 全体の毛の長さに掛ける倍率。0 なら毛が生えない
    std::array<uint8_t, 4> joints; // 影響を受けるジョイントの番号
    DirectX::XMFLOAT4 weights;     // その割合 (合計 1)
};

struct MeshData
{
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};

// ローポリのキツネをなめらかに細分化し、部位ごとの毛の長さと毛並みを設定する
MeshData CreateFox(const GlbModel& model);

// 元データの座標を CreateFox が作るメッシュの座標へ変換する行列
DirectX::XMMATRIX FoxSourceToMesh();

// 足元の高さ (メッシュの座標)
float FoxGroundHeight();

MeshData CreateTorus(float majorRadius, float minorRadius, uint32_t majorSegments, uint32_t minorSegments);
