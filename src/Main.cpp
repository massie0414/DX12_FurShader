#include "FurRenderer.h"

#include <objbase.h>
#include <windowsx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <vector>

using namespace DirectX;

namespace
{
    struct App
    {
        std::unique_ptr<FurRenderer> renderer;
        Skeleton skeleton;
        AnimationClip walkClip;

        // 調整できるパラメーター
        MeshType mesh = MeshType::Fox;
        float furLength = 0.30f;
        int density = 60;
        int shellCount = 64;
        bool wind = true;
        bool autoRotate = true;
        bool walking = true;
        float cameraDistance = 3.1f;

        // マウス操作
        bool dragging = false;
        POINT lastMouse{};
        XMFLOAT2 dragDelta{}; // 前フレームからの移動量 (ピクセル)

        // キツネを見るカメラの位置。キツネは回さず、カメラが周りを回る
        float cameraYaw = 0.5f;
        float cameraPitch = 0.3f;

        // 物体 (トーラス) の回転と、それに遅れて追従する毛の動き
        XMFLOAT4 orientation{ 0, 0, 0, 1 };
        XMFLOAT3 angularVelocity{ 0, 0, 0 };
        XMFLOAT3 furVelocity{ 0, 0, 0 };
        XMFLOAT3 furAcceleration{ 0, 0, 0 };
        float time = 0.0f;

        float walkTime = 0.0f;
        float walkWeight = 0.0f; // 0 = 静止ポーズ, 1 = 歩行
        float travelDistance = 0.0f;

        // 骨の行列 (メッシュの座標系) と、バネで遅れてそれを追いかける毛の行列
        std::vector<XMFLOAT4X4> joints;
        std::vector<XMFLOAT4X4> furJoints;
        std::vector<XMFLOAT4X4> furJointVelocities;
    };

    void LoadFox(App& app, const GlbModel& fox)
    {
        const auto clip = std::find_if(fox.animations.begin(), fox.animations.end(),
                                       [](const AnimationClip& a) { return a.name == "Walk"; });
        if (clip == fox.animations.end())
            throw std::runtime_error("Fox.glb: Walk animation was not found");
        if (fox.skeleton.jointNodes.size() > kMaxJoints)
            throw std::runtime_error("Fox.glb: too many joints");
        app.skeleton = fox.skeleton;
        app.walkClip = *clip;
    }

    void UpdateWalk(App& app, float dt)
    {
        // 歩き始めと立ち止まりは、静止ポーズと混ぜてなめらかにつなぐ
        const float target = app.walking ? 1.0f : 0.0f;
        app.walkWeight += (target - app.walkWeight) * (1.0f - std::exp(-6.0f * dt));
        // 接地している足が後ろへ動く速さの平均。これに合わせて進めば足が滑って見えない
        constexpr float kWalkSpeed = 1.9f;
        app.travelDistance += kWalkSpeed * app.walkWeight * dt;

        app.walkTime = std::fmod(app.walkTime + dt, app.walkClip.duration);

        // 骨の行列は元データの座標系なので、前後に変換を挟んでメッシュの座標系に直す
        const XMMATRIX toMesh = FoxSourceToMesh();
        const XMMATRIX toSource = XMMatrixInverse(nullptr, toMesh);
        app.joints = ComputeSkinMatrices(app.skeleton, app.walkClip, app.walkTime, app.walkWeight);
        for (XMFLOAT4X4& joint : app.joints)
            XMStoreFloat4x4(&joint, toSource * XMLoadFloat4x4(&joint) * toMesh);
    }

    void UpdateFurJoints(App& app, float dt)
    {
        if (app.furJoints.empty())
        {
            app.furJoints = app.joints;
            app.furJointVelocities.resize(app.joints.size()); // ゼロ初期化
        }

        // 行列の要素ごとにバネで追わせる。得られる行列は純粋な回転ではなくなるが、
        // 現在の姿勢との位置の差を求めるだけなので問題ない
        constexpr float kStiffness = 250.0f;
        constexpr float kDamping = 14.0f;
        for (size_t i = 0; i < app.joints.size(); ++i)
        {
            const XMMATRIX target = XMLoadFloat4x4(&app.joints[i]);
            XMMATRIX position = XMLoadFloat4x4(&app.furJoints[i]);
            XMMATRIX velocity = XMLoadFloat4x4(&app.furJointVelocities[i]);
            velocity += ((target - position) * kStiffness - velocity * kDamping) * dt;
            position += velocity * dt;
            XMStoreFloat4x4(&app.furJoints[i], position);
            XMStoreFloat4x4(&app.furJointVelocities[i], velocity);
        }
    }

    void SetJoints(const App& app, FurConstants& c)
    {
        // 骨のないトーラスは、動かない骨 1 本に付いているものとして扱う
        if (app.mesh != MeshType::Fox)
        {
            XMStoreFloat4x4(&c.joints[0], XMMatrixIdentity());
            return;
        }
        for (size_t i = 0; i < app.joints.size(); ++i)
        {
            c.joints[i] = app.joints[i];
            XMStoreFloat4x4(&c.jointLags[i], XMLoadFloat4x4(&app.furJoints[i]) - XMLoadFloat4x4(&app.joints[i]));
        }
    }

    void UpdateRotation(App& app, float dt)
    {
        // ドラッグ中はマウスに追従し、離すと自動回転の速度へなめらかに戻る
        XMVECTOR target = XMVectorSet(0, app.autoRotate ? 0.4f : 0.0f, 0, 0);
        float response = 2.0f;
        if (app.dragging)
        {
            const float scale = 0.008f / dt;
            target = XMVectorSet(-app.dragDelta.y * scale, -app.dragDelta.x * scale, 0, 0);
            response = 25.0f;
        }
        app.dragDelta = {};

        XMVECTOR velocity = XMLoadFloat3(&app.angularVelocity);
        velocity = XMVectorLerp(velocity, target, 1.0f - std::exp(-response * dt));
        XMStoreFloat3(&app.angularVelocity, velocity);

        // キツネの場合は、物体を回す代わりにカメラを逆向きに回す
        if (app.mesh == MeshType::Fox)
        {
            app.cameraYaw = std::fmod(app.cameraYaw + app.angularVelocity.y * dt, XM_2PI);
            app.cameraPitch = std::clamp(app.cameraPitch - app.angularVelocity.x * dt, 0.03f, 1.4f); // 地面に潜らない範囲
        }

        const float speed = XMVectorGetX(XMVector3Length(velocity));
        if (speed > 1e-4f && app.mesh != MeshType::Fox)
        {
            const XMVECTOR delta = XMQuaternionRotationAxis(velocity, speed * dt);
            const XMVECTOR orientation = XMQuaternionMultiply(XMLoadFloat4(&app.orientation), delta);
            XMStoreFloat4(&app.orientation, XMQuaternionNormalize(orientation));
        }

        // 減衰の弱いバネで追従させると、急に止めたとき毛が行き過ぎて揺れ戻る
        constexpr float kStiffness = 90.0f;
        constexpr float kDamping = 7.0f;
        XMVECTOR furVelocity = XMLoadFloat3(&app.furVelocity);
        XMVECTOR furAcceleration = XMLoadFloat3(&app.furAcceleration);
        furAcceleration += ((velocity - furVelocity) * kStiffness - furAcceleration * kDamping) * dt;
        furVelocity += furAcceleration * dt;
        XMStoreFloat3(&app.furVelocity, furVelocity);
        XMStoreFloat3(&app.furAcceleration, furAcceleration);
    }

    FurConstants BuildConstants(const App& app)
    {
        const bool isFox = app.mesh == MeshType::Fox;

        // トーラスは大きいので少し離れ、穴が見えるように高い位置から見下ろす
        const float cameraDistance = app.cameraDistance * (isFox ? 1.0f : 1.4f);
        const float yaw = isFox ? app.cameraYaw : 0.0f;
        const float pitch = isFox ? app.cameraPitch : 0.6f;
        const XMVECTOR cameraPos = XMVectorSet(std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                                               -std::cos(yaw) * std::cos(pitch), 0.0f) * cameraDistance;
        const XMMATRIX view = XMMatrixLookAtLH(cameraPos, XMVectorZero(), XMVectorSet(0, 1, 0, 0));
        const XMMATRIX proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(45.0f), app.renderer->AspectRatio(), 0.1f, 50.0f);

        FurConstants c{};
        XMStoreFloat4x4(&c.world, isFox ? XMMatrixIdentity() : XMMatrixRotationQuaternion(XMLoadFloat4(&app.orientation)));
        XMStoreFloat4x4(&c.viewProj, view * proj);
        XMStoreFloat3(&c.cameraPos, cameraPos);
        c.time = app.time;
        XMStoreFloat3(&c.lightDir, XMVector3Normalize(XMVectorSet(-0.55f, 0.75f, -0.6f, 0.0f)));
        c.furLength = app.furLength;
        c.gravity = { 0.0f, -0.35f, 0.0f };
        c.density = float(app.density) * (isFox ? 2.0f : 1.0f); // 細い体に合わせて毛も細かくする
        c.angularVelocity = isFox ? XMFLOAT3{ 0, 0, 0 } : app.furVelocity;
        c.groundHeight = FoxGroundHeight();
        c.travelDistance = app.travelDistance;
        c.windStrength = app.wind ? 0.35f : 0.0f;
        c.shellCount = uint32_t(app.shellCount);
        c.useTexture = isFox;
        SetJoints(app, c);
        return c;
    }

    void OnKeyDown(App& app, HWND window, WPARAM key)
    {
        switch (key)
        {
        case VK_ESCAPE: DestroyWindow(window); break;
        case '1': app.mesh = MeshType::Fox; break;
        case '2': app.mesh = MeshType::Torus; break;
        case 'A': app.walking = !app.walking; break;
        case 'W': app.wind = !app.wind; break;
        case VK_SPACE: app.autoRotate = !app.autoRotate; break;
        case VK_UP: app.furLength = std::min(app.furLength + 0.02f, 0.60f); break;
        case VK_DOWN: app.furLength = std::max(app.furLength - 0.02f, 0.02f); break;
        case VK_RIGHT: app.density = std::min(app.density + 5, 200); break;
        case VK_LEFT: app.density = std::max(app.density - 5, 10); break;
        case VK_PRIOR: app.shellCount = std::min(app.shellCount + 4, 128); break;
        case VK_NEXT: app.shellCount = std::max(app.shellCount - 4, 4); break;
        }
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        App* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!app)
            return DefWindowProcW(window, message, wParam, lParam);

        switch (message)
        {
        case WM_KEYDOWN:
            OnKeyDown(*app, window, wParam);
            return 0;
        case WM_LBUTTONDOWN:
            app->dragging = true;
            app->lastMouse = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            SetCapture(window);
            return 0;
        case WM_MOUSEMOVE:
            if (app->dragging)
            {
                const POINT mouse = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                app->dragDelta.x += float(mouse.x - app->lastMouse.x);
                app->dragDelta.y += float(mouse.y - app->lastMouse.y);
                app->lastMouse = mouse;
            }
            return 0;
        case WM_LBUTTONUP:
            ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
            app->dragging = false;
            return 0;
        case WM_MOUSEWHEEL:
            app->cameraDistance = std::clamp(
                app->cameraDistance - 0.3f * GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA, 1.6f, 12.0f);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    std::filesystem::path ExeDirectory()
    {
        wchar_t exePath[MAX_PATH];
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        return std::filesystem::path(exePath).parent_path();
    }

    void UpdateTitle(const App& app, HWND window, float fps)
    {
        wchar_t title[256];
        swprintf_s(title, L"DX12 Fur Shader | %.0f fps | 長さ %.2f [↑↓] | 密度 %d [←→] | 層数 %d [PgUp/PgDn] | 風 %s [W] | 歩行 %s [A]",
                   fps, app.furLength, app.density, app.shellCount, app.wind ? L"ON" : L"OFF",
                   app.walking ? L"ON" : L"OFF");
        SetWindowTextW(window, title);
    }

    int Run(HINSTANCE instance, int showCommand)
    {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

        WNDCLASSEXW windowClass{ sizeof(windowClass) };
        windowClass.lpfnWndProc = WindowProc;
        windowClass.hInstance = instance;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = L"DX12FurShader";
        RegisterClassExW(&windowClass);

        RECT rect = { 0, 0, 1280, 720 };
        AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
        const HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"DX12 Fur Shader", WS_OVERLAPPEDWINDOW,
                                            CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
                                            nullptr, nullptr, instance, nullptr);
        if (!window)
            throw std::runtime_error("CreateWindowEx failed");

        App app;
        XMStoreFloat4(&app.orientation, XMQuaternionRotationRollPitchYaw(0.0f, 0.3f, 0.0f));
        RECT client{};
        GetClientRect(window, &client);
        const std::filesystem::path exeDirectory = ExeDirectory();
        const GlbModel fox = LoadGlb(exeDirectory / L"assets" / L"Fox" / L"Fox.glb");
        LoadFox(app, fox);
        app.renderer = std::make_unique<FurRenderer>(window, client.right, client.bottom,
                                                     exeDirectory / L"shaders", fox);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&app));

        // 例外で抜けたとき、残ったウィンドウが破棄済みの app を参照しないようにする
        struct Detach
        {
            HWND window;
            ~Detach() { SetWindowLongPtrW(window, GWLP_USERDATA, 0); }
        } detach{ window };

        ShowWindow(window, showCommand);

        using Clock = std::chrono::steady_clock;
        auto previous = Clock::now();
        float titleTimer = 0.0f;
        int titleFrames = 0;

        for (;;)
        {
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                if (message.message == WM_QUIT)
                    return static_cast<int>(message.wParam);
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }

            if (IsIconic(window))
            {
                WaitMessage(); // 最小化中は描画しない
                previous = Clock::now();
                continue;
            }

            GetClientRect(window, &client);
            app.renderer->Resize(client.right, client.bottom);

            const auto now = Clock::now();
            const float elapsed = std::chrono::duration<float>(now - previous).count();
            previous = now;

            // 処理落ちしてもバネの計算が発散しないように上限を設ける
            const float dt = std::clamp(elapsed, 0.0001f, 0.033f);
            app.time += dt;
            UpdateRotation(app, dt);
            UpdateWalk(app, dt);
            UpdateFurJoints(app, dt);
            app.renderer->Render(app.mesh, BuildConstants(app));

            titleTimer += elapsed;
            ++titleFrames;
            if (titleTimer >= 0.5f)
            {
                UpdateTitle(app, window, titleFrames / titleTimer);
                titleTimer = 0.0f;
                titleFrames = 0;
            }
        }
    }
}

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int showCommand)
{
    // GLB の JSON と画像の読み込みに使う。プロセス終了まで有効にしておく
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 1;

    try
    {
        return Run(instance, showCommand);
    }
    catch (const std::exception& e)
    {
        MessageBoxA(nullptr, e.what(), "DX12 Fur Shader", MB_OK | MB_ICONERROR);
        return 1;
    }
}
