#include "Animation.h"

#include <algorithm>
#include <cmath>

using namespace DirectX;

namespace
{
    XMVECTOR Sample(const AnimationClip::Channel& channel, float time)
    {
        const auto next = std::upper_bound(channel.times.begin(), channel.times.end(), time);
        if (next == channel.times.begin())
            return XMLoadFloat4(&channel.values.front());
        if (next == channel.times.end())
            return XMLoadFloat4(&channel.values.back());

        const size_t i = next - channel.times.begin();
        const float t = (time - channel.times[i - 1]) / (channel.times[i] - channel.times[i - 1]);
        const XMVECTOR a = XMLoadFloat4(&channel.values[i - 1]);
        const XMVECTOR b = XMLoadFloat4(&channel.values[i]);
        return channel.path == AnimationClip::Path::Rotation ? XMQuaternionSlerp(a, b, t) : XMVectorLerp(a, b, t);
    }
}

std::vector<XMFLOAT4X4> ComputeSkinMatrices(const Skeleton& skeleton, const AnimationClip& clip, float time, float weight)
{
    std::vector<Pose> poses;
    for (const Skeleton::Node& node : skeleton.nodes)
        poses.push_back(node.restPose);

    const float loopedTime = clip.duration > 0.0f ? std::fmod(time, clip.duration) : 0.0f;
    for (const AnimationClip::Channel& channel : clip.channels)
    {
        Pose& pose = poses[channel.node];
        const XMVECTOR value = Sample(channel, loopedTime);
        if (channel.path == AnimationClip::Path::Rotation)
            XMStoreFloat4(&pose.rotation, XMQuaternionSlerp(XMLoadFloat4(&pose.rotation), value, weight));
        else
            XMStoreFloat3(&pose.translation, XMVectorLerp(XMLoadFloat3(&pose.translation), value, weight));
    }

    // 親から子の順に並んでいるので、1 回の走査で全ノードの行列が決まる
    std::vector<XMFLOAT4X4> global(poses.size());
    for (size_t i = 0; i < poses.size(); ++i)
    {
        XMMATRIX matrix = XMMatrixAffineTransformation(XMLoadFloat3(&poses[i].scale), XMVectorZero(),
                                                       XMLoadFloat4(&poses[i].rotation), XMLoadFloat3(&poses[i].translation));
        if (skeleton.nodes[i].parent >= 0)
            matrix *= XMLoadFloat4x4(&global[skeleton.nodes[i].parent]);
        XMStoreFloat4x4(&global[i], matrix);
    }

    std::vector<XMFLOAT4X4> result(skeleton.jointNodes.size());
    for (size_t i = 0; i < result.size(); ++i)
        XMStoreFloat4x4(&result[i], XMLoadFloat4x4(&skeleton.inverseBindMatrices[i])
                                        * XMLoadFloat4x4(&global[skeleton.jointNodes[i]]));
    return result;
}
