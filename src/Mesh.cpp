#include "Mesh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <utility>
#include <stdexcept>
#include <string_view>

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

    // ------------------------------------------------------------ キツネ

    // 以下の座標は、元データの Z を反転した左手系 (頭が -Z、尾が +Z、足元が Y = 0、全長約 155)

    // 原点を中心に、全長が約 2.6 になるように縮める
    constexpr float kFoxScale = 2.6f / 155.0f;
    constexpr XMFLOAT3 kFoxCenter = { 0.0f, 38.0f, 10.0f };

    struct FurStyle
    {
        std::string_view jointPrefix;
        float length;
        XMFLOAT3 comb;
    };

    // ボーン名の先頭で部位を見分ける。上から順に照合する
    constexpr FurStyle kFoxStyles[] = {
        { "b_Tail01", 0.42f, { 0.0f, -0.2f, 1.2f } },
        { "b_Tail", 0.62f, { 0.0f, -0.1f, 1.2f } },
        { "b_Head", 0.13f, { 0.0f, 0.1f, 1.5f } },
        { "b_Neck", 0.36f, { 0.0f, -0.5f, 1.2f } },
        { "b_RightUpperArm", 0.24f, { 0.0f, -1.1f, 0.6f } },
        { "b_LeftUpperArm", 0.24f, { 0.0f, -1.1f, 0.6f } },
        { "b_RightLeg01", 0.28f, { 0.0f, -0.9f, 0.9f } },
        { "b_LeftLeg01", 0.28f, { 0.0f, -0.9f, 0.9f } },
        { "b_RightLeg02", 0.20f, { 0.0f, -1.2f, 0.5f } },
        { "b_LeftLeg02", 0.20f, { 0.0f, -1.2f, 0.5f } },
        { "b_RightF", 0.09f, { 0.0f, -1.2f, 0.2f } }, // ForeArm, Foot
        { "b_LeftF", 0.09f, { 0.0f, -1.2f, 0.2f } },
        { "b_RightHand", 0.07f, { 0.0f, -1.0f, 0.2f } },
        { "b_LeftHand", 0.07f, { 0.0f, -1.0f, 0.2f } },
        { "", 0.34f, { 0.0f, -0.4f, 1.3f } }, // 胴体
    };

    const FurStyle& FindFoxStyle(std::string_view jointName)
    {
        return *std::find_if(std::begin(kFoxStyles), std::end(kFoxStyles),
                             [&](const FurStyle& style) { return jointName.starts_with(style.jointPrefix); });
    }

    Vertex CreateFoxVertex(const GlbModel& model, size_t index)
    {
        const XMFLOAT3& p = model.positions[index];
        Vertex v{};
        v.position = { p.x, p.y, -p.z };
        v.uv = model.uvs[index];

        // スキニングのウェイトで混ぜるので、部位の境目もなめらかにつながる
        const XMFLOAT4& w = model.weights[index];
        const float weights[4] = { w.x, w.y, w.z, w.w };
        XMVECTOR comb = XMVectorZero();
        for (int i = 0; i < 4; ++i)
        {
            const FurStyle& style = FindFoxStyle(model.jointNames[model.joints[index][i]]);
            v.furLength += style.length * weights[i];
            comb += XMLoadFloat3(&style.comb) * weights[i];
        }
        XMStoreFloat3(&v.comb, comb);
        for (int i = 0; i < 4; ++i)
            v.joints[i] = static_cast<uint8_t>(model.joints[index][i]);
        v.weights = w;

        // 鼻先には生やさない
        v.furLength *= std::clamp((v.position.z + 66.0f) / 5.0f, 0.0f, 1.0f);
        return v;
    }

    // 3 頂点のウェイトを混ぜ、影響の大きい 4 本に絞る
    void InterpolateWeights(const Vertex (&corner)[3], const float (&bary)[3], Vertex& out)
    {
        std::map<uint8_t, float> sums;
        for (int i = 0; i < 3; ++i)
        {
            const float weights[4] = { corner[i].weights.x, corner[i].weights.y, corner[i].weights.z, corner[i].weights.w };
            for (int j = 0; j < 4; ++j)
                if (weights[j] * bary[i] > 0.0f)
                    sums[corner[i].joints[j]] += weights[j] * bary[i];
        }

        std::vector<std::pair<uint8_t, float>> sorted(sums.begin(), sums.end());
        std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        sorted.resize(4);

        const float total = sorted[0].second + sorted[1].second + sorted[2].second + sorted[3].second;
        for (int i = 0; i < 4; ++i)
            out.joints[i] = sorted[i].first;
        out.weights = { sorted[0].second / total, sorted[1].second / total, sorted[2].second / total, sorted[3].second / total };
    }

    // Phong Tessellation: 各頂点の接平面へ投影した点を混ぜて、平らな三角形に丸みをつける
    Vertex InterpolateCurved(const Vertex (&corner)[3], const float (&bary)[3])
    {
        constexpr float kRoundness = 0.7f;

        XMVECTOR flat = XMVectorZero();
        XMVECTOR normal = XMVectorZero();
        XMVECTOR uv = XMVectorZero();
        XMVECTOR comb = XMVectorZero();
        float furLength = 0.0f;
        for (int i = 0; i < 3; ++i)
        {
            flat += XMLoadFloat3(&corner[i].position) * bary[i];
            normal += XMLoadFloat3(&corner[i].normal) * bary[i];
            uv += XMLoadFloat2(&corner[i].uv) * bary[i];
            comb += XMLoadFloat3(&corner[i].comb) * bary[i];
            furLength += corner[i].furLength * bary[i];
        }

        XMVECTOR curved = XMVectorZero();
        for (int i = 0; i < 3; ++i)
        {
            const XMVECTOR n = XMLoadFloat3(&corner[i].normal);
            const XMVECTOR toPlane = XMVector3Dot(flat - XMLoadFloat3(&corner[i].position), n) * n;
            curved += (flat - toPlane) * bary[i];
        }

        Vertex v;
        XMStoreFloat3(&v.position, XMVectorLerp(flat, curved, kRoundness));
        XMStoreFloat3(&v.normal, XMVector3Normalize(normal));
        XMStoreFloat2(&v.uv, uv);
        XMStoreFloat3(&v.comb, comb);
        v.furLength = furLength;
        InterpolateWeights(corner, bary, v);
        return v;
    }

    void AppendSubdivided(MeshData& mesh, const Vertex (&corner)[3], uint32_t segments)
    {
        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        const auto index = [&](uint32_t row, uint32_t column) { return base + row * (row + 1) / 2 + column; };

        for (uint32_t row = 0; row <= segments; ++row)
        {
            for (uint32_t column = 0; column <= row; ++column)
            {
                const float bary[3] = {
                    float(segments - row) / segments, float(row - column) / segments, float(column) / segments
                };
                mesh.vertices.push_back(InterpolateCurved(corner, bary));
            }
        }
        for (uint32_t row = 0; row < segments; ++row)
        {
            for (uint32_t column = 0; column <= row; ++column)
            {
                mesh.indices.insert(mesh.indices.end(),
                                    { index(row, column), index(row + 1, column), index(row + 1, column + 1) });
                if (column < row)
                    mesh.indices.insert(mesh.indices.end(),
                                        { index(row, column), index(row + 1, column + 1), index(row, column + 1) });
            }
        }
    }

    // テクスチャ上の点が、モデル表面のどこにあるかを求める
    Vertex FindVertexAtUv(const std::vector<Vertex>& triangles, XMFLOAT2 uv)
    {
        for (size_t i = 0; i < triangles.size(); i += 3)
        {
            const XMFLOAT2 a = triangles[i].uv;
            const XMFLOAT2 b = triangles[i + 1].uv;
            const XMFLOAT2 c = triangles[i + 2].uv;
            const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
            if (area == 0.0f)
                continue;
            const float s = ((uv.x - a.x) * (c.y - a.y) - (c.x - a.x) * (uv.y - a.y)) / area;
            const float t = ((b.x - a.x) * (uv.y - a.y) - (uv.x - a.x) * (b.y - a.y)) / area;
            if (s >= 0.0f && t >= 0.0f && s + t <= 1.0f)
                return InterpolateCurved({ triangles[i], triangles[i + 1], triangles[i + 2] }, { 1.0f - s - t, s, t });
        }
        throw std::runtime_error("Fox: eye position was not found");
    }

    void AppendEye(MeshData& mesh, const Vertex& surface)
    {
        constexpr float kRadius = 1.7f;
        constexpr XMFLOAT2 kDarkUv = { 632.0f / 1024.0f, 487.0f / 1024.0f }; // 鼻の黒を流用する
        const XMVECTOR center = XMLoadFloat3(&surface.position) - XMLoadFloat3(&surface.normal) * (kRadius * 0.35f);

        AppendGrid(mesh, 12, 16, [&](float s, float t) {
            const float latitude = (s - 0.5f) * XM_PI;
            const float longitude = t * XM_2PI;
            const XMVECTOR normal = XMVectorSet(std::cos(latitude) * std::cos(longitude), std::sin(latitude),
                                                std::cos(latitude) * std::sin(longitude), 0.0f);
            Vertex v{};
            XMStoreFloat3(&v.position, center + normal * kRadius);
            XMStoreFloat3(&v.normal, normal);
            v.uv = kDarkUv;
            v.joints = surface.joints; // 顔と一緒に動かす
            v.weights = surface.weights;
            return v;
        });
    }
}

MeshData CreateFox(const GlbModel& model)
{
    std::vector<Vertex> corners;
    for (size_t i = 0; i < model.positions.size(); i += 3)
    {
        // Z の反転で三角形の向きが逆になるので、頂点の順番を入れ替えて戻す
        corners.push_back(CreateFoxVertex(model, i));
        corners.push_back(CreateFoxVertex(model, i + 2));
        corners.push_back(CreateFoxVertex(model, i + 1));
    }

    // 同じ位置の頂点で面の法線を合計し、なめらかな法線を作る
    std::map<std::array<float, 3>, XMFLOAT3> normals;
    const auto key = [](const Vertex& v) { return std::array{ v.position.x, v.position.y, v.position.z }; };
    for (size_t i = 0; i < corners.size(); i += 3)
    {
        const XMVECTOR a = XMLoadFloat3(&corners[i].position);
        const XMVECTOR faceNormal = XMVector3Cross(XMLoadFloat3(&corners[i + 1].position) - a,
                                                   XMLoadFloat3(&corners[i + 2].position) - a);
        for (size_t j = i; j < i + 3; ++j)
        {
            XMFLOAT3& sum = normals[key(corners[j])];
            XMStoreFloat3(&sum, XMLoadFloat3(&sum) + faceNormal);
        }
    }
    for (Vertex& v : corners)
        XMStoreFloat3(&v.normal, XMVector3Normalize(XMLoadFloat3(&normals[key(v)])));

    MeshData mesh;
    for (size_t i = 0; i < corners.size(); i += 3)
        AppendSubdivided(mesh, { corners[i], corners[i + 1], corners[i + 2] }, 6);

    // 元のモデルには目がないので、顔の左右に黒い球を付け足す
    AppendEye(mesh, FindVertexAtUv(corners, { 556.0f / 1024.0f, 515.0f / 1024.0f }));
    AppendEye(mesh, FindVertexAtUv(corners, { 102.0f / 1024.0f, 808.0f / 1024.0f }));

    for (Vertex& v : mesh.vertices)
        XMStoreFloat3(&v.position, (XMLoadFloat3(&v.position) - XMLoadFloat3(&kFoxCenter)) * kFoxScale);
    return mesh;
}

XMMATRIX FoxSourceToMesh()
{
    return XMMatrixScaling(1.0f, 1.0f, -1.0f)
         * XMMatrixTranslation(-kFoxCenter.x, -kFoxCenter.y, -kFoxCenter.z)
         * XMMatrixScaling(kFoxScale, kFoxScale, kFoxScale);
}

float FoxGroundHeight()
{
    return -kFoxCenter.y * kFoxScale; // 元データでは足元が Y = 0
}

MeshData CreateTorus(float majorRadius, float minorRadius, uint32_t majorSegments, uint32_t minorSegments)
{
    MeshData mesh;
    AppendGrid(mesh, minorSegments, majorSegments, [&](float s, float t) {
        const float phi = s * XM_2PI;
        const float theta = t * XM_2PI;

        Vertex v{};
        v.normal = { std::cos(phi) * std::cos(theta), std::sin(phi), std::cos(phi) * std::sin(theta) };
        v.position = {
            majorRadius * std::cos(theta) + minorRadius * v.normal.x,
            minorRadius * v.normal.y,
            majorRadius * std::sin(theta) + minorRadius * v.normal.z,
        };
        v.uv = { s, t };
        v.furLength = 1.0f;
        v.weights = { 1.0f, 0.0f, 0.0f, 0.0f };
        return v;
    });
    return mesh;
}
