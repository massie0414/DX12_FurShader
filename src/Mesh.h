#pragma once

#include <DirectXMath.h>
#include <cstdint>
#include <vector>

struct Vertex
{
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 normal;
    DirectX::XMFLOAT3 uv; // xy: 毛を植える格子の座標, z: 面の番号
};

struct MeshData
{
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};

// 極に毛が密集しないよう、立方体を膨らませて作る球
MeshData CreateCubeSphere(float radius, uint32_t segments);

MeshData CreateTorus(float majorRadius, float minorRadius, uint32_t majorSegments, uint32_t minorSegments);
