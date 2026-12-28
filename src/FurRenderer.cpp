#include "FurRenderer.h"

#include <d3dcompiler.h>

#include <cstdio>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <utility>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

namespace
{
    constexpr float kClearColor[4] = { 0.16f, 0.19f, 0.24f, 1.0f };

    void ThrowIfFailed(HRESULT hr, const char* what)
    {
        if (SUCCEEDED(hr))
            return;
        char message[256];
        std::snprintf(message, sizeof(message), "%s failed (HRESULT 0x%08X)", what, static_cast<unsigned>(hr));
        throw std::runtime_error(message);
    }

    D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
    {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = resource;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = after;
        return barrier;
    }

    ComPtr<ID3DBlob> CompileShader(const std::wstring& path, const char* entryPoint, const char* target)
    {
        // DirectXMath の行列 (行優先) を転置せずに渡せるようにする
        UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_PACK_MATRIX_ROW_MAJOR;
#ifdef _DEBUG
        flags |= D3DCOMPILE_DEBUG;
#endif
        ComPtr<ID3DBlob> code;
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                              entryPoint, target, flags, 0, &code, &errors);
        if (FAILED(hr) && errors)
            throw std::runtime_error(static_cast<const char*>(errors->GetBufferPointer()));
        ThrowIfFailed(hr, "Loading shaders/Fur.hlsl");
        return code;
    }
}

FurRenderer::FurRenderer(HWND window, uint32_t width, uint32_t height, const std::wstring& shaderPath)
    : m_width(width), m_height(height)
{
    CreateDevice();
    CreateSwapChain(window);
    CreateFrameResources();
    CreateSizeDependentResources();
    CreatePipeline(shaderPath);
    CreateMeshes();
}

FurRenderer::~FurRenderer()
{
    // GPU が使用中のリソースを解放しないよう、完了を待ってから破棄する
    try { WaitForGpu(); } catch (...) {}
    if (m_fenceEvent)
        CloseHandle(m_fenceEvent);
}

// ---------------------------------------------------------------- 初期化

void FurRenderer::CreateDevice()
{
    UINT factoryFlags = 0;
#ifdef _DEBUG
    // デバッグレイヤーは Windows の「グラフィックス ツール」が必要。無ければ使わずに続行する
    ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
    {
        debug->EnableDebugLayer();
        factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
    }
#endif
    ThrowIfFailed(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory)), "CreateDXGIFactory2");

    // 高性能な GPU から順に試す
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; !m_device
         && SUCCEEDED(m_factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)));
         ++i)
    {
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device));
    }
    if (!m_device)
    {
        // 対応 GPU が無い環境ではソフトウェア実装 (WARP) を使う
        ThrowIfFailed(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)), "EnumWarpAdapter");
        ThrowIfFailed(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)), "D3D12CreateDevice");
    }

#ifdef _DEBUG
    ComPtr<ID3D12InfoQueue> infoQueue;
    if (SUCCEEDED(m_device.As(&infoQueue)))
    {
        infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);
        infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, TRUE);
    }
#endif

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ThrowIfFailed(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_queue)), "CreateCommandQueue");

    ThrowIfFailed(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)), "CreateFence");
    m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!m_fenceEvent)
        throw std::runtime_error("CreateEvent failed");
}

void FurRenderer::CreateSwapChain(HWND window)
{
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = m_width;
    desc.Height = m_height;
    desc.Format = kColorFormat;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = kFrameCount;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    ComPtr<IDXGISwapChain1> swapChain;
    ThrowIfFailed(m_factory->CreateSwapChainForHwnd(m_queue.Get(), window, &desc, nullptr, nullptr, &swapChain),
                  "CreateSwapChainForHwnd");
    ThrowIfFailed(swapChain.As(&m_swapChain), "IDXGISwapChain3");
    m_factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
}

void FurRenderer::CreateFrameResources()
{
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.NumDescriptors = 1;
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    ThrowIfFailed(m_device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_rtvHeap)), "CreateDescriptorHeap(RTV)");
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    ThrowIfFailed(m_device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_dsvHeap)), "CreateDescriptorHeap(DSV)");

    // 定数バッファは 256 バイト境界に揃える必要がある
    const uint64_t constantSize = (sizeof(FurConstants) + 255) & ~uint64_t(255);
    for (Frame& frame : m_frames)
    {
        ThrowIfFailed(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&frame.allocator)),
                      "CreateCommandAllocator");
        frame.constantBuffer = CreateBuffer(constantSize, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        const D3D12_RANGE noRead{};
        ThrowIfFailed(frame.constantBuffer->Map(0, &noRead, reinterpret_cast<void**>(&frame.constants)), "Map");
    }

    ThrowIfFailed(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_frames[0].allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&m_commandList)), "CreateCommandList");
    ThrowIfFailed(m_commandList->Close(), "Close");
}

void FurRenderer::CreateSizeDependentResources()
{
    for (uint32_t i = 0; i < kFrameCount; ++i)
        ThrowIfFailed(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_frames[i].backBuffer)), "GetBuffer");

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = m_width;
    desc.Height = m_height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = kSampleCount;

    desc.Format = kColorFormat;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = kColorFormat;
    std::memcpy(clear.Color, kClearColor, sizeof(kClearColor));
    ThrowIfFailed(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                    D3D12_RESOURCE_STATE_RENDER_TARGET, &clear, IID_PPV_ARGS(&m_msaaColor)),
                  "CreateCommittedResource(color)");

    desc.Format = kDepthFormat;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
    clear = {};
    clear.Format = kDepthFormat;
    clear.DepthStencil.Depth = 1.0f;
    ThrowIfFailed(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                    D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear, IID_PPV_ARGS(&m_msaaDepth)),
                  "CreateCommittedResource(depth)");

    m_device->CreateRenderTargetView(m_msaaColor.Get(), nullptr, m_rtvHeap->GetCPUDescriptorHandleForHeapStart());
    m_device->CreateDepthStencilView(m_msaaDepth.Get(), nullptr, m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
}

void FurRenderer::CreatePipeline(const std::wstring& shaderPath)
{
    // ルートシグネチャ: 定数バッファ (b0) を 1 つだけ使う
    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rootDesc{};
    rootDesc.NumParameters = 1;
    rootDesc.pParameters = &parameter;
    rootDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> signature;
    ComPtr<ID3DBlob> errors;
    ThrowIfFailed(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &errors),
                  "D3D12SerializeRootSignature");
    ThrowIfFailed(m_device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                                IID_PPV_ARGS(&m_rootSignature)), "CreateRootSignature");

    const ComPtr<ID3DBlob> vs = CompileShader(shaderPath, "VSMain", "vs_5_1");
    const ComPtr<ID3DBlob> ps = CompileShader(shaderPath, "PSMain", "ps_5_1");

    const D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, position), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, normal), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, uv), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = m_rootSignature.Get();
    desc.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
    desc.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
    desc.InputLayout = { inputLayout, static_cast<UINT>(std::size(inputLayout)) };
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;

    // 半透明合成ではなく Alpha to Coverage を使う。
    // 深度バッファがそのまま効くので、層を並べ替えなくても正しく重なる。
    desc.BlendState.AlphaToCoverageEnable = TRUE;
    desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    desc.SampleMask = UINT_MAX;

    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    desc.RasterizerState.DepthClipEnable = TRUE;

    desc.DepthStencilState.DepthEnable = TRUE;
    desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;

    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = kColorFormat;
    desc.DSVFormat = kDepthFormat;
    desc.SampleDesc.Count = kSampleCount;
    ThrowIfFailed(m_device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&m_pipeline)), "CreateGraphicsPipelineState");
}

void FurRenderer::CreateMeshes()
{
    const MeshData meshes[] = {
        CreateCubeSphere(1.0f, 48),
        CreateTorus(1.05f, 0.30f, 160, 56),
    };
    static_assert(std::size(meshes) == size_t(MeshType::Count));

    ID3D12CommandAllocator* allocator = m_frames[0].allocator.Get();
    ThrowIfFailed(allocator->Reset(), "Reset(allocator)");
    ThrowIfFailed(m_commandList->Reset(allocator, nullptr), "Reset(commandList)");

    // アップロードヒープ経由で GPU 専用メモリへコピーする
    std::vector<ComPtr<ID3D12Resource>> stagingBuffers; // コピー完了まで保持
    auto upload = [&](const void* data, uint64_t size, D3D12_RESOURCE_STATES finalState) {
        ComPtr<ID3D12Resource> staging = CreateBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        void* mapped = nullptr;
        const D3D12_RANGE noRead{};
        ThrowIfFailed(staging->Map(0, &noRead, &mapped), "Map");
        std::memcpy(mapped, data, size);
        staging->Unmap(0, nullptr);

        // バッファは COMMON から COPY_DEST へ暗黙に遷移する
        ComPtr<ID3D12Resource> buffer = CreateBuffer(size, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON);
        m_commandList->CopyBufferRegion(buffer.Get(), 0, staging.Get(), 0, size);
        const D3D12_RESOURCE_BARRIER barrier = Transition(buffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, finalState);
        m_commandList->ResourceBarrier(1, &barrier);
        stagingBuffers.push_back(staging);
        return buffer;
    };

    for (size_t i = 0; i < m_meshes.size(); ++i)
    {
        const MeshData& source = meshes[i];
        const UINT vertexSize = static_cast<UINT>(source.vertices.size() * sizeof(Vertex));
        const UINT indexSize = static_cast<UINT>(source.indices.size() * sizeof(uint32_t));

        GpuMesh& mesh = m_meshes[i];
        mesh.vertexBuffer = upload(source.vertices.data(), vertexSize, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        mesh.indexBuffer = upload(source.indices.data(), indexSize, D3D12_RESOURCE_STATE_INDEX_BUFFER);
        mesh.vertexView = { mesh.vertexBuffer->GetGPUVirtualAddress(), vertexSize, sizeof(Vertex) };
        mesh.indexView = { mesh.indexBuffer->GetGPUVirtualAddress(), indexSize, DXGI_FORMAT_R32_UINT };
        mesh.indexCount = static_cast<uint32_t>(source.indices.size());
    }

    ThrowIfFailed(m_commandList->Close(), "Close");
    ID3D12CommandList* lists[] = { m_commandList.Get() };
    m_queue->ExecuteCommandLists(1, lists);
    WaitForGpu();
}

ComPtr<ID3D12Resource> FurRenderer::CreateBuffer(uint64_t size, D3D12_HEAP_TYPE heapType, D3D12_RESOURCE_STATES state)
{
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = heapType;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ComPtr<ID3D12Resource> buffer;
    ThrowIfFailed(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&buffer)),
                  "CreateCommittedResource(buffer)");
    return buffer;
}

// ---------------------------------------------------------------- 毎フレームの処理

void FurRenderer::Resize(uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0 || (width == m_width && height == m_height))
        return;

    WaitForGpu();
    m_width = width;
    m_height = height;

    // ResizeBuffers の前にバックバッファへの参照をすべて手放す必要がある
    for (Frame& frame : m_frames)
        frame.backBuffer.Reset();
    m_msaaColor.Reset();
    m_msaaDepth.Reset();

    ThrowIfFailed(m_swapChain->ResizeBuffers(kFrameCount, width, height, kColorFormat, 0), "ResizeBuffers");
    CreateSizeDependentResources();
}

void FurRenderer::Render(MeshType meshType, const FurConstants& constants)
{
    // このフレーム用のリソースを GPU が使い終わるまで待つ
    Frame& frame = m_frames[m_swapChain->GetCurrentBackBufferIndex()];
    WaitForFence(frame.fenceValue);

    *frame.constants = constants;

    ThrowIfFailed(frame.allocator->Reset(), "Reset(allocator)");
    ThrowIfFailed(m_commandList->Reset(frame.allocator.Get(), m_pipeline.Get()), "Reset(commandList)");

    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
    m_commandList->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    m_commandList->ClearRenderTargetView(rtv, kClearColor, 0, nullptr);
    m_commandList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

    const D3D12_VIEWPORT viewport = { 0.0f, 0.0f, float(m_width), float(m_height), 0.0f, 1.0f };
    const D3D12_RECT scissor = { 0, 0, LONG(m_width), LONG(m_height) };
    m_commandList->RSSetViewports(1, &viewport);
    m_commandList->RSSetScissorRects(1, &scissor);

    m_commandList->SetGraphicsRootSignature(m_rootSignature.Get());
    m_commandList->SetGraphicsRootConstantBufferView(0, frame.constantBuffer->GetGPUVirtualAddress());

    const GpuMesh& mesh = m_meshes[size_t(meshType)];
    m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_commandList->IASetVertexBuffers(0, 1, &mesh.vertexView);
    m_commandList->IASetIndexBuffer(&mesh.indexView);

    // シェル法の要: 1 回のドローコールで全層を描く (1 インスタンス = 1 層)
    m_commandList->DrawIndexedInstanced(mesh.indexCount, constants.shellCount, 0, 0, 0);

    // MSAA の結果をバックバッファへ解決する
    D3D12_RESOURCE_BARRIER barriers[2] = {
        Transition(m_msaaColor.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
        Transition(frame.backBuffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RESOLVE_DEST),
    };
    m_commandList->ResourceBarrier(2, barriers);
    m_commandList->ResolveSubresource(frame.backBuffer.Get(), 0, m_msaaColor.Get(), 0, kColorFormat);
    for (D3D12_RESOURCE_BARRIER& barrier : barriers)
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
    m_commandList->ResourceBarrier(2, barriers);

    ThrowIfFailed(m_commandList->Close(), "Close");
    ID3D12CommandList* lists[] = { m_commandList.Get() };
    m_queue->ExecuteCommandLists(1, lists);
    ThrowIfFailed(m_swapChain->Present(1, 0), "Present");

    frame.fenceValue = ++m_lastFenceValue;
    ThrowIfFailed(m_queue->Signal(m_fence.Get(), frame.fenceValue), "Signal");
}

void FurRenderer::WaitForFence(uint64_t value)
{
    if (m_fence->GetCompletedValue() >= value)
        return;
    ThrowIfFailed(m_fence->SetEventOnCompletion(value, m_fenceEvent), "SetEventOnCompletion");
    WaitForSingleObject(m_fenceEvent, INFINITE);
}

void FurRenderer::WaitForGpu()
{
    if (!m_queue || !m_fence || !m_fenceEvent)
        return;
    const uint64_t value = ++m_lastFenceValue;
    ThrowIfFailed(m_queue->Signal(m_fence.Get(), value), "Signal");
    WaitForFence(value);
}
