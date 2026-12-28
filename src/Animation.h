#pragma once

#include <DirectXMath.h>
#include <string>
#include <vector>

struct Pose
{
    DirectX::XMFLOAT3 translation{ 0, 0, 0 };
    DirectX::XMFLOAT4 rotation{ 0, 0, 0, 1 };
    DirectX::XMFLOAT3 scale{ 1, 1, 1 };
};

struct Skeleton
{
    struct Node
    {
        int parent = -1; // 必ず自分より前の番号になる。親がなければ -1
        Pose restPose;
    };
    std::vector<Node> nodes;
    std::vector<int> jointNodes; // ジョイント番号 → ノード番号
    std::vector<DirectX::XMFLOAT4X4> inverseBindMatrices;
};

struct AnimationClip
{
    enum class Path { Translation, Rotation };
    struct Channel
    {
        int node = 0;
        Path path = Path::Rotation;
        std::vector<float> times;
        std::vector<DirectX::XMFLOAT4> values; // Translation では w を使わない
    };
    std::string name;
    float duration = 0.0f;
    std::vector<Channel> channels;
};

// clip の time 秒目の姿勢と静止ポーズを weight (0 = 静止, 1 = clip) で混ぜ、
// 静止形状の頂点を動かす行列をジョイントごとに求める (元データの座標系)
std::vector<DirectX::XMFLOAT4X4> ComputeSkinMatrices(const Skeleton& skeleton, const AnimationClip& clip,
                                                      float time, float weight);
