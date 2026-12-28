#include "GlbLoader.h"

#include <windows.h>
#include <wincodec.h>

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>

#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "windowscodecs.lib")

using namespace DirectX;
using winrt::Windows::Data::Json::JsonArray;
using winrt::Windows::Data::Json::JsonObject;

namespace
{
    constexpr uint32_t kGlbMagic = 0x46546C67;  // "glTF"
    constexpr uint32_t kChunkJson = 0x4E4F534A; // "JSON"
    constexpr uint32_t kChunkBin = 0x004E4942;  // "BIN\0"
    constexpr uint32_t kFloat = 5126;
    constexpr uint32_t kUnsignedShort = 5123;

    uint32_t ReadU32(const std::vector<uint8_t>& data, size_t offset)
    {
        if (data.size() < 4 || offset > data.size() - 4)
            throw std::runtime_error("GLB: unexpected end of file");
        uint32_t value;
        std::memcpy(&value, data.data() + offset, sizeof(value));
        return value;
    }

    uint32_t GetUint(const JsonObject& object, const wchar_t* name)
    {
        return static_cast<uint32_t>(object.GetNamedNumber(name));
    }

    size_t GetOffset(const JsonObject& object)
    {
        return static_cast<size_t>(object.GetNamedNumber(L"byteOffset", 0.0));
    }

    template <typename T>
    std::vector<T> ReadAccessor(const JsonObject& root, const std::vector<uint8_t>& bin, uint32_t index,
                                uint32_t componentType, std::wstring_view type)
    {
        const JsonObject accessor = root.GetNamedArray(L"accessors").GetObjectAt(index);
        if (GetUint(accessor, L"componentType") != componentType || accessor.GetNamedString(L"type") != type)
            throw std::runtime_error("GLB: unsupported vertex format");

        const JsonObject view = root.GetNamedArray(L"bufferViews").GetObjectAt(GetUint(accessor, L"bufferView"));
        const size_t count = GetUint(accessor, L"count");
        const size_t stride = static_cast<size_t>(view.GetNamedNumber(L"byteStride", double(sizeof(T))));
        const size_t offset = GetOffset(view) + GetOffset(accessor);
        if (count == 0 || offset + (count - 1) * stride + sizeof(T) > bin.size())
            throw std::runtime_error("GLB: accessor is out of range");

        std::vector<T> result(count);
        for (size_t i = 0; i < count; ++i)
            std::memcpy(&result[i], bin.data() + offset + i * stride, sizeof(T));
        return result;
    }

    Skeleton ReadSkeleton(const JsonObject& root, const std::vector<uint8_t>& bin)
    {
        const auto readFloats = [](const JsonObject& node, const wchar_t* name, float* out, uint32_t count) {
            if (!node.HasKey(name))
                return;
            const JsonArray values = node.GetNamedArray(name);
            for (uint32_t i = 0; i < count; ++i)
                out[i] = static_cast<float>(values.GetNumberAt(i));
        };

        const JsonArray nodes = root.GetNamedArray(L"nodes");
        Skeleton skeleton;
        skeleton.nodes.resize(nodes.Size());
        for (uint32_t i = 0; i < nodes.Size(); ++i)
        {
            const JsonObject node = nodes.GetObjectAt(i);
            Pose& pose = skeleton.nodes[i].restPose;
            readFloats(node, L"translation", &pose.translation.x, 3);
            readFloats(node, L"rotation", &pose.rotation.x, 4);
            readFloats(node, L"scale", &pose.scale.x, 3);
            if (!node.HasKey(L"children"))
                continue;
            for (const auto& child : node.GetNamedArray(L"children"))
            {
                const uint32_t index = static_cast<uint32_t>(child.GetNumber());
                if (index <= i || index >= nodes.Size())
                    throw std::runtime_error("GLB: unsupported node order");
                skeleton.nodes[index].parent = static_cast<int>(i);
            }
        }

        const JsonObject skin = root.GetNamedArray(L"skins").GetObjectAt(0);
        for (const auto& joint : skin.GetNamedArray(L"joints"))
        {
            const uint32_t index = static_cast<uint32_t>(joint.GetNumber());
            if (index >= nodes.Size())
                throw std::runtime_error("GLB: joint node is out of range");
            skeleton.jointNodes.push_back(static_cast<int>(index));
        }
        // glTF の列優先・列ベクトルの行列は、DirectXMath の行優先・行ベクトルの行列とメモリ上の並びが同じ
        skeleton.inverseBindMatrices =
            ReadAccessor<XMFLOAT4X4>(root, bin, GetUint(skin, L"inverseBindMatrices"), kFloat, L"MAT4");
        if (skeleton.inverseBindMatrices.size() != skeleton.jointNodes.size())
            throw std::runtime_error("GLB: joint counts do not match");
        return skeleton;
    }

    std::vector<AnimationClip> ReadAnimations(const JsonObject& root, const std::vector<uint8_t>& bin, size_t nodeCount)
    {
        std::vector<AnimationClip> clips;
        for (const auto& item : root.GetNamedArray(L"animations"))
        {
            const JsonObject animation = item.GetObject();
            const JsonArray samplers = animation.GetNamedArray(L"samplers");
            AnimationClip clip;
            clip.name = winrt::to_string(animation.GetNamedString(L"name", L""));

            for (const auto& channelItem : animation.GetNamedArray(L"channels"))
            {
                const JsonObject target = channelItem.GetObject().GetNamedObject(L"target");
                const JsonObject sampler = samplers.GetObjectAt(GetUint(channelItem.GetObject(), L"sampler"));
                const winrt::hstring path = target.GetNamedString(L"path");
                if (sampler.GetNamedString(L"interpolation", L"LINEAR") != L"LINEAR"
                    || (path != L"rotation" && path != L"translation") || GetUint(target, L"node") >= nodeCount)
                    throw std::runtime_error("GLB: unsupported animation channel");

                AnimationClip::Channel channel;
                channel.node = static_cast<int>(GetUint(target, L"node"));
                channel.times = ReadAccessor<float>(root, bin, GetUint(sampler, L"input"), kFloat, L"SCALAR");
                if (path == L"rotation")
                {
                    channel.path = AnimationClip::Path::Rotation;
                    channel.values = ReadAccessor<XMFLOAT4>(root, bin, GetUint(sampler, L"output"), kFloat, L"VEC4");
                }
                else
                {
                    channel.path = AnimationClip::Path::Translation;
                    for (const XMFLOAT3& v : ReadAccessor<XMFLOAT3>(root, bin, GetUint(sampler, L"output"), kFloat, L"VEC3"))
                        channel.values.push_back({ v.x, v.y, v.z, 0.0f });
                }
                if (channel.times.size() != channel.values.size())
                    throw std::runtime_error("GLB: animation key counts do not match");
                clip.duration = std::max(clip.duration, channel.times.back());
                clip.channels.push_back(std::move(channel));
            }
            clips.push_back(std::move(clip));
        }
        return clips;
    }

    GlbModel Parse(const std::vector<uint8_t>& file)
    {
        if (ReadU32(file, 0) != kGlbMagic || ReadU32(file, 4) != 2)
            throw std::runtime_error("GLB: not a glTF 2.0 binary file");

        // ヘッダー (12 バイト) の後に「長さ・種類・中身」のチャンクが並ぶ
        std::string json;
        std::vector<uint8_t> bin;
        for (size_t offset = 12; offset < file.size();)
        {
            const uint32_t length = ReadU32(file, offset);
            const uint32_t type = ReadU32(file, offset + 4);
            offset += 8;
            if (length > file.size() - offset)
                throw std::runtime_error("GLB: chunk is out of range");
            const auto begin = file.begin() + offset;
            if (type == kChunkJson)
                json.assign(begin, begin + length);
            else if (type == kChunkBin)
                bin.assign(begin, begin + length);
            offset += length;
        }

        const JsonObject root = JsonObject::Parse(winrt::to_hstring(json));
        const JsonObject primitive =
            root.GetNamedArray(L"meshes").GetObjectAt(0).GetNamedArray(L"primitives").GetObjectAt(0);
        if (primitive.HasKey(L"indices"))
            throw std::runtime_error("GLB: indexed meshes are not supported");
        const JsonObject attributes = primitive.GetNamedObject(L"attributes");

        GlbModel model;
        model.positions = ReadAccessor<XMFLOAT3>(root, bin, GetUint(attributes, L"POSITION"), kFloat, L"VEC3");
        model.uvs = ReadAccessor<XMFLOAT2>(root, bin, GetUint(attributes, L"TEXCOORD_0"), kFloat, L"VEC2");
        model.joints = ReadAccessor<std::array<uint16_t, 4>>(root, bin, GetUint(attributes, L"JOINTS_0"), kUnsignedShort, L"VEC4");
        model.weights = ReadAccessor<XMFLOAT4>(root, bin, GetUint(attributes, L"WEIGHTS_0"), kFloat, L"VEC4");

        const size_t count = model.positions.size();
        if (count % 3 != 0 || model.uvs.size() != count || model.joints.size() != count || model.weights.size() != count)
            throw std::runtime_error("GLB: vertex counts do not match");

        model.skeleton = ReadSkeleton(root, bin);
        model.animations = ReadAnimations(root, bin, model.skeleton.nodes.size());
        for (const int nodeIndex : model.skeleton.jointNodes)
        {
            const JsonObject node = root.GetNamedArray(L"nodes").GetObjectAt(static_cast<uint32_t>(nodeIndex));
            model.jointNames.push_back(winrt::to_string(node.GetNamedString(L"name", L"")));
        }
        for (const auto& joints : model.joints)
            for (const uint16_t joint : joints)
                if (joint >= model.jointNames.size())
                    throw std::runtime_error("GLB: joint index is out of range");

        const JsonObject image = root.GetNamedArray(L"images").GetObjectAt(0);
        const JsonObject view = root.GetNamedArray(L"bufferViews").GetObjectAt(GetUint(image, L"bufferView"));
        const size_t offset = GetOffset(view);
        const size_t length = GetUint(view, L"byteLength");
        if (offset + length > bin.size())
            throw std::runtime_error("GLB: image is out of range");
        model.baseColorImage.assign(bin.begin() + offset, bin.begin() + offset + length);
        return model;
    }
}

GlbModel LoadGlb(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        throw std::runtime_error("Cannot open " + path.filename().string());
    const std::vector<uint8_t> file{ std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>() };

    try
    {
        return Parse(file);
    }
    catch (const winrt::hresult_error& e)
    {
        throw std::runtime_error("GLB: " + winrt::to_string(e.message()));
    }
}

Image DecodeImage(const std::vector<uint8_t>& file)
{
    try
    {
        const auto factory = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);

        winrt::com_ptr<IWICStream> stream;
        winrt::check_hresult(factory->CreateStream(stream.put()));
        winrt::check_hresult(stream->InitializeFromMemory(const_cast<BYTE*>(file.data()), static_cast<DWORD>(file.size())));

        winrt::com_ptr<IWICBitmapDecoder> decoder;
        winrt::check_hresult(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.put()));
        winrt::com_ptr<IWICBitmapFrameDecode> frame;
        winrt::check_hresult(decoder->GetFrame(0, frame.put()));

        winrt::com_ptr<IWICFormatConverter> converter;
        winrt::check_hresult(factory->CreateFormatConverter(converter.put()));
        winrt::check_hresult(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                                   nullptr, 0.0, WICBitmapPaletteTypeCustom));

        Image image;
        winrt::check_hresult(converter->GetSize(&image.width, &image.height));
        const UINT stride = image.width * 4;
        image.pixels.resize(size_t(stride) * image.height);
        winrt::check_hresult(converter->CopyPixels(nullptr, stride, static_cast<UINT>(image.pixels.size()), image.pixels.data()));
        return image;
    }
    catch (const winrt::hresult_error& e)
    {
        throw std::runtime_error("Image decoding failed: " + winrt::to_string(e.message()));
    }
}
