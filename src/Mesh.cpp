#include "Mesh.h"

#include <cmath>

using namespace DirectX;

namespace
{
    // evaluate(s, t) (s, t は 0..1) を格子状に評価して面を張る。
    // cross(dP/ds, dP/dt) が外向きになるようにすると表面が時計回りになる。
    template <typename Evaluate>
    void AppendGrid(MeshData& mesh, uint32_t countS, uint32_t countT, Evaluate evaluate)
    {
        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        for (uint32_t t = 0; t <= countT; ++t)
            for (uint32_t s = 0; s <= countS; ++s)
                mesh.vertices.push_back(evaluate(float(s) / countS, float(t) / countT));

        const uint32_t stride = countS + 1;
        for (uint32_t t = 0; t < countT; ++t)
        {
            for (uint32_t s = 0; s < countS; ++s)
            {
                const uint32_t a = base + t * stride + s;
                const uint32_t b = a + 1;
                const uint32_t c = a + stride;
                const uint32_t d = c + 1;
                mesh.indices.insert(mesh.indices.end(), { a, b, c, b, d, c });
            }
        }
    }
}

MeshData CreateCubeSphere(float radius, uint32_t segments)
{
    static const XMFLOAT3 kFaceNormals[6] = {
        { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 },
    };

    MeshData mesh;
    for (int face = 0; face < 6; ++face)
    {
        const XMFLOAT3 n = kFaceNormals[face];
        const XMVECTOR axisN = XMLoadFloat3(&n);
        const XMVECTOR axisS = XMVectorSet(n.y, n.z, n.x, 0);
        const XMVECTOR axisT = XMVector3Cross(axisN, axisS);

        AppendGrid(mesh, segments, segments, [&](float s, float t) {
            // tan を通すと格子が等角度になり、毛の密度がほぼ均一になる
            const float x = std::tan((s - 0.5f) * XM_PIDIV2);
            const float y = std::tan((t - 0.5f) * XM_PIDIV2);
            const XMVECTOR direction = XMVector3Normalize(axisN + axisS * x + axisT * y);

            Vertex v;
            XMStoreFloat3(&v.position, direction * radius);
            XMStoreFloat3(&v.normal, direction);
            v.uv = { s, t, float(face) };
            return v;
        });
    }
    return mesh;
}

MeshData CreateTorus(float majorRadius, float minorRadius, uint32_t majorSegments, uint32_t minorSegments)
{
    // 球の 1 面 (弧の長さ π/2) を UV 1.0 とし、それに近い密度になる整数に丸める。
    // 整数にするのは、継ぎ目で毛が途中で切れないようにするため。
    const float uvMajor = std::round(XM_2PI * majorRadius / XM_PIDIV2);
    const float uvMinor = std::round(XM_2PI * minorRadius / XM_PIDIV2);

    MeshData mesh;
    AppendGrid(mesh, minorSegments, majorSegments, [&](float s, float t) {
        const float phi = s * XM_2PI;
        const float theta = t * XM_2PI;
        const XMFLOAT3 normal = {
            std::cos(phi) * std::cos(theta), std::sin(phi), std::cos(phi) * std::sin(theta)
        };

        Vertex v;
        v.position = {
            majorRadius * std::cos(theta) + minorRadius * normal.x,
            minorRadius * normal.y,
            majorRadius * std::sin(theta) + minorRadius * normal.z,
        };
        v.normal = normal;
        v.uv = { s * uvMinor, t * uvMajor, 0.0f };
        return v;
    });
    return mesh;
}
