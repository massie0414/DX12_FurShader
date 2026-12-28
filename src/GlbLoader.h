#pragma once

#include "Animation.h"

#include <DirectXMath.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// GLB から読み取った生のデータ。3 頂点ごとに 1 つの三角形になる
struct GlbModel
{
    std::vector<DirectX::XMFLOAT3> positions;
    std::vector<DirectX::XMFLOAT2> uvs;
    std::vector<std::array<uint16_t, 4>> joints;
    std::vector<DirectX::XMFLOAT4> weights;
    std::vector<std::string> jointNames;
    Skeleton skeleton;
    std::vector<AnimationClip> animations;
    std::vector<uint8_t> baseColorImage; // PNG などのファイルそのもの
};

struct Image
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels; // RGBA8
};

// Fox.glb を読むための最小限のローダー。
// インデックスなし・スキンあり・画像埋め込みの、メッシュ 1 つのモデルだけに対応する。
// 使う前に COM を初期化しておくこと。
GlbModel LoadGlb(const std::filesystem::path& path);

Image DecodeImage(const std::vector<uint8_t>& file);
