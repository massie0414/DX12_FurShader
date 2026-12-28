#pragma once

#include "Mesh.h"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

constexpr uint32_t kMaxJoints = 32;

// shaders/Fur.hlsl の cbuffer FurConstants と並びを一致させること
struct FurConstants
{
    DirectX::XMFLOAT4X4 world;
    DirectX::XMFLOAT4X4 viewProj;
    DirectX::XMFLOAT3 cameraPos;
    float time;
    DirectX::XMFLOAT3 lightDir;
    float furLength;
    DirectX::XMFLOAT3 gravity;
    float density;
    DirectX::XMFLOAT3 angularVelocity;
    float windStrength;
    uint32_t shellCount;
    uint32_t useTexture;
    float groundHeight;
    float travelDistance;
    DirectX::XMFLOAT4X4 joints[kMaxJoints];
    DirectX::XMFLOAT4X4 jointLags[kMaxJoints];
};
static_assert(sizeof(FurConstants) == 208 + 2 * 64 * kMaxJoints);

enum class MeshType { Fox, Torus, Count };

class FurRenderer
{
public:
    FurRenderer(HWND window, uint32_t width, uint32_t height, const std::filesystem::path& shaderDir, const GlbModel& fox);
    ~FurRenderer();

    FurRenderer(const FurRenderer&) = delete;
    FurRenderer& operator=(const FurRenderer&) = delete;

    void Resize(uint32_t width, uint32_t height);
    void Render(MeshType mesh, const FurConstants& constants);

    float AspectRatio() const { return float(m_width) / float(m_height); }

private:
    template <typename T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;

    static constexpr uint32_t kFrameCount = 2;
    static constexpr uint32_t kSampleCount = 4;
    static constexpr DXGI_FORMAT kColorFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    static constexpr DXGI_FORMAT kDepthFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;

    struct Frame
    {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12Resource> backBuffer;
        ComPtr<ID3D12Resource> constantBuffer;
        FurConstants* constants = nullptr; // constantBuffer を Map したままのポインタ
        uint64_t fenceValue = 0;
    };

    struct GpuMesh
    {
        ComPtr<ID3D12Resource> vertexBuffer;
        ComPtr<ID3D12Resource> indexBuffer;
        D3D12_VERTEX_BUFFER_VIEW vertexView{};
        D3D12_INDEX_BUFFER_VIEW indexView{};
        uint32_t indexCount = 0;
    };

    void CreateDevice();
    void CreateSwapChain(HWND window);
    void CreateFrameResources();
    void CreateSizeDependentResources();
    void CreatePipelines(const std::filesystem::path& shaderDir);
    void CreateAssets(const GlbModel& fox);

    // コピー命令をコマンドリストに積む。staging は GPU の処理が終わるまで保持すること
    using StagingBuffers = std::vector<ComPtr<ID3D12Resource>>;
    ComPtr<ID3D12Resource> UploadBuffer(const void* data, uint64_t size, D3D12_RESOURCE_STATES finalState, StagingBuffers& staging);
    ComPtr<ID3D12Resource> UploadTexture(const Image& image, StagingBuffers& staging);

    ComPtr<ID3D12Resource> CreateBuffer(uint64_t size, D3D12_HEAP_TYPE heapType, D3D12_RESOURCE_STATES state);
    void WaitForFence(uint64_t value);
    void WaitForGpu();

    uint32_t m_width;
    uint32_t m_height;

    ComPtr<IDXGIFactory6> m_factory;
    ComPtr<ID3D12Device> m_device;
    ComPtr<ID3D12CommandQueue> m_queue;
    ComPtr<IDXGISwapChain3> m_swapChain;
    ComPtr<ID3D12GraphicsCommandList> m_commandList;

    ComPtr<ID3D12Fence> m_fence;
    HANDLE m_fenceEvent = nullptr;
    uint64_t m_lastFenceValue = 0;

    std::array<Frame, kFrameCount> m_frames;

    // フリップモデルのスワップチェーンは MSAA にできないので、別に用意して最後に Resolve する
    ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
    ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
    ComPtr<ID3D12Resource> m_msaaColor;
    ComPtr<ID3D12Resource> m_msaaDepth;

    ComPtr<ID3D12RootSignature> m_rootSignature;
    ComPtr<ID3D12PipelineState> m_furPipeline;
    ComPtr<ID3D12PipelineState> m_groundPipeline;
    ComPtr<ID3D12PipelineState> m_shadowPipeline;

    std::array<GpuMesh, size_t(MeshType::Count)> m_meshes;
    ComPtr<ID3D12DescriptorHeap> m_srvHeap;
    ComPtr<ID3D12Resource> m_baseColorTexture;
};
