// SPDX-License-Identifier: GPL-2.0-or-later
// Launcher kit: Windows host loop, Win32 window + dedicated D3D12 device. Host tier: Win32, D3D12/DXGI and
// the Dear ImGui Win32/DX12 backends; no SDK or game headers. Diagnostics go through Callbacks::log.
//
// Window: either a classic captioned window or (Config::custom_frame) a borderless window that keeps the
// native behaviours (system shadow, Win11 rounded corners, Alt+F4, taskbar menu, Aero snap when resizable).
// The client area covers the whole window and the UI draws its own title bar; WM_NCHITTEST turns the
// UI's drag rect into HTCAPTION so Windows moves the window itself.
//
// Frame loop: render on demand. A frame is rendered after any dispatched message, while a mouse button is
// held, while text input is active, while kit motion or the game asks for frames, and for 3 frames after
// the last such activity; otherwise the thread sleeps in MsgWaitForMultipleObjectsEx.

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>
#include <backends/imgui_impl_dx12.h>
#include <backends/imgui_impl_win32.h>

#include "kit_capture.h"
#include "kit_host.h"
#include "kit_motion.h"
#include "kit_widgets.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace ui_kit::host {

namespace {

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr uint32_t kBuffers = 2;
constexpr uint32_t kSrvSlots = 16;  // slot 0: ImGui font atlas, slots 1..15: TextureBackend
constexpr uint32_t kSettleFrames = 3;
constexpr DWORD kIdleWaitMs = 100;
constexpr DWORD kPadWaitMs = 16;
constexpr uint32_t kPerfWindow = 120;
// Windows runs its own message loop while the user drags a border or the title bar; this timer keeps the UI
// drawn (and resized) meanwhile.
constexpr UINT_PTR kSizeMoveTimerId = 0x5A1;
constexpr UINT kSizeMoveTimerMs = 15;
// Pacing fallback (see RenderFrame): frames may run at up to this multiple of the display's refresh rate
// before the loop sleeps, with this many frames of burst allowance.
constexpr double kPaceRateFactor = 1.5;
constexpr double kPaceBurstFrames = 2.0;
constexpr uint32_t kRefreshQueryFrames = 240;  // how often the refresh rate of the window's monitor is re-read

// Refresh period of the monitor the window is on, in milliseconds (60 Hz when it cannot be read).
double MonitorRefreshMs(HWND hwnd) {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (hwnd && GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi) &&
        EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) {
        return 1000.0 / double(dm.dmDisplayFrequency);
    }
    return 1000.0 / 60.0;
}
// How long the loop keeps rendering after the last input while an item is hovered or focused: longer than
// Dear ImGui's tooltip delays (0.30 s for the pointer, 0.40 s for keyboard / gamepad focus).
constexpr double kTooltipSettleS = 0.6;
// Dear ImGui's frame time while capturing (the same on every run).
constexpr float kCaptureDeltaS = 1.0f / 60.0f;

// DPI of the primary monitor as it is now. GetDpiForSystem reports the value from sign-in, which is stale
// after the display scale was changed in the same session. shcore.dll is loaded at run time (no new import).
UINT PrimaryMonitorDpi() {
    UINT dpi = GetDpiForSystem();
    if (HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        const auto fn =
            reinterpret_cast<GetDpiForMonitorFn>(reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor")));
        UINT dx = 0, dy = 0;
        const HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        if (fn && SUCCEEDED(fn(mon, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) && dx != 0) dpi = dx;
        FreeLibrary(shcore);
    }
    return dpi;
}

// dwmapi.dll is loaded at run time so the executable gains no new import; these mirror the SDK values.
constexpr DWORD kDwmUseImmersiveDarkMode = 20;  // DWMWA_USE_IMMERSIVE_DARK_MODE
constexpr DWORD kDwmWindowCornerPreference = 33;  // DWMWA_WINDOW_CORNER_PREFERENCE (Windows 11)
constexpr int kDwmCornerRound = 2;                 // DWMWCP_ROUND
struct DwmMargins {                                // layout of MARGINS (uxtheme.h)
    int left, right, top, bottom;
};
using DwmExtendFrameFn = HRESULT(WINAPI*)(HWND, const DwmMargins*);
using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

double Ms(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

bool Inside(const ImVec4& r, float x, float y) { return x >= r.x && x < r.z && y >= r.y && y < r.w; }

class Host;

// TextureBackend over the host's shader-visible SRV heap. Uploads are synchronous on a dedicated command
// list, so they are legal from setup, from a frame callback and from on_before_teardown.
class D3D12Textures final : public TextureBackend {
public:
    explicit D3D12Textures(Host& host) : host_(host) {}
    bool Create(const ImageRGBA8& image, bool opaque, Texture& out) override;
    void Destroy(Texture& texture) override;
    bool IsSoftware() const override { return false; }

    uint32_t LiveCount() const {
        uint32_t n = 0;
        for (uint32_t i = 1; i < kSrvSlots; ++i) n += res_[i] ? 1u : 0u;
        return n;
    }
    void ReleaseAll() {
        for (auto& r : res_) r.Reset();
    }

private:
    Host& host_;
    std::array<ComPtr<ID3D12Resource>, kSrvSlots> res_{};  // index 0 never used (font atlas slot)
};

class Host {
public:
    Host(const Config& cfg, const Callbacks& cb, HINSTANCE inst) : cfg_(cfg), cb_(cb), inst_(inst), textures_(*this) {}

    RunResult Run(bool* closed_by_os);

    // ---- shared with D3D12Textures -------------------------------------------------------------------
    void Log(const char* fmt, ...) {
        if (!cb_.log) return;
        char buf[1024];
        va_list ap;
        va_start(ap, fmt);
        if (std::vsnprintf(buf, sizeof(buf), fmt, ap) < 0) buf[0] = '\0';
        va_end(ap);
        cb_.log(buf);
    }

    void WaitGpu() {
        if (!queue_ || !fence_ || !fence_ev_) return;
        const uint64_t target = ++fence_val_;
        if (SUCCEEDED(queue_->Signal(fence_.Get(), target)) && fence_->GetCompletedValue() < target) {
            fence_->SetEventOnCompletion(target, fence_ev_);
            WaitForSingleObject(fence_ev_, 5000);
        }
    }

    ID3D12Device* Device() const { return dev_.Get(); }
    ID3D12CommandQueue* Queue() const { return queue_.Get(); }
    ID3D12CommandAllocator* UploadAllocator() const { return upload_alloc_.Get(); }
    ID3D12GraphicsCommandList* UploadList() const { return upload_cl_.Get(); }
    D3D12_CPU_DESCRIPTOR_HANDLE SrvCpu(uint32_t slot) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srv_heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += size_t(slot) * srv_inc_;
        return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE SrvGpu(uint32_t slot) const {
        D3D12_GPU_DESCRIPTOR_HANDLE h = srv_heap_->GetGPUDescriptorHandleForHeapStart();
        h.ptr += uint64_t(slot) * srv_inc_;
        return h;
    }

private:
    static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HitTest(HWND h, LPARAM lp) const;

    bool CreateWindowAndFrame();
    bool CreateDevice();
    bool CaptureBackbuffer(ID3D12Resource* src, const fs::path& bmp_path);
    void ResizeSwapchain(uint32_t w, uint32_t h);
    void Rebuild();
    void RenderFrame();
    void SizeMoveTick();
    void UpdatePlacement();
    void ReportPerf(bool final_report);
    void ShutdownD3D();
    void DestroyHostWindow();
    void FailInit(const char* why);

    float AutoScale(UINT dpi) const {
        if (cfg_.forced_scale > 0.0f) return cfg_.forced_scale;
        return std::clamp(float(dpi) / 96.0f, 1.0f, 2.5f);
    }

    const Config& cfg_;
    const Callbacks& cb_;
    HINSTANCE inst_ = nullptr;
    std::wstring class_name_;
    bool class_registered_ = false;
    HMODULE dwmapi_ = nullptr;

    HWND hwnd_ = nullptr;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    float scale_ = 1.0f;
    bool quit_ = false;
    bool closed_by_os_ = false;
    bool device_lost_ = false;  // Present reported a removed or reset device; the loop ends
    bool programmatic_destroy_ = false;
    UINT pending_dpi_ = 0;        // set by WM_DPICHANGED, consumed on the loop
    bool pending_resize_ = false;  // set by WM_SIZE once the swapchain exists
    bool loop_running_ = false;    // between the first and the last iteration of the frame loop
    bool in_frame_ = false;        // inside RenderFrame (no nested frame from a timer message)
    bool in_size_move_ = false;    // between WM_ENTERSIZEMOVE and WM_EXITSIZEMOVE
    double refresh_ms_ = 1000.0 / 60.0;  // refresh period of the window's monitor (pacing fallback)
    double pace_budget_ = kPaceBurstFrames;  // frames the loop may still draw before it has to sleep
    Clock::time_point t_pace_{};             // when the budget was last topped up
    LONG frame_w_ = 0, frame_h_ = 0;  // system frame around the client area (zero with the custom frame)
    WindowPlacement placement_;       // last placement seen while neither maximized nor minimized
    WindowRequest last_request_;   // drag rects of the last rendered frame, for WM_NCHITTEST

    ComPtr<ID3D12Device> dev_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<IDXGISwapChain3> swap_;
    ComPtr<ID3D12DescriptorHeap> rtv_heap_;
    ComPtr<ID3D12DescriptorHeap> srv_heap_;
    uint32_t rtv_inc_ = 0;
    uint32_t srv_inc_ = 0;
    ComPtr<ID3D12Resource> bb_[kBuffers];
    ComPtr<ID3D12CommandAllocator> alloc_[kBuffers];
    ComPtr<ID3D12GraphicsCommandList> cl_;
    ComPtr<ID3D12CommandAllocator> upload_alloc_;
    ComPtr<ID3D12GraphicsCommandList> upload_cl_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE fence_ev_ = nullptr;
    uint64_t fence_val_ = 0;

    ImGuiContext* imgui_ctx_ = nullptr;
    ImGuiContext* prev_imgui_ctx_ = nullptr;
    bool win32_backend_ = false;
    bool dx12_backend_ = false;
    D3D12Textures textures_;

    // Frame loop state.
    Clock::time_point t_open_{};
    Clock::time_point t_last_frame_{};
    uint32_t frames_rendered_ = 0;
    bool seq_capture_ = false;
    bool seq_ok_ = true;
    bool seq_done_ = false;
    bool bmp_done_ = false;
    bool capture_mode_ = false;  // a capture was requested: only the game's own input reaches Dear ImGui

    // Perf log accumulators (per kPerfWindow rendered frames) and totals.
    double perf_build_ms_ = 0.0;
    double perf_record_ms_ = 0.0;
    double perf_present_ms_ = 0.0;
    uint32_t perf_frames_ = 0;
    uint32_t perf_idle_ = 0;
    uint64_t total_idle_ = 0;
};

// ---- TextureBackend -------------------------------------------------------------------------------------

bool D3D12Textures::Create(const ImageRGBA8& image, bool /*opaque: the DX12 backend always blends*/, Texture& out) {
    out = Texture{};
    ID3D12Device* dev = host_.Device();
    if (!dev || !host_.Queue() || !host_.UploadList()) {
        host_.Log("kit host: texture create failed (no device)");
        return false;
    }
    if (image.Empty()) {
        host_.Log("kit host: texture create failed (empty %dx%d image)", image.w, image.h);
        return false;
    }
    uint32_t slot = 0;
    for (uint32_t i = 1; i < kSrvSlots; ++i) {
        if (!res_[i]) {
            slot = i;
            break;
        }
    }
    if (slot == 0) {
        host_.Log("kit host: texture create failed (all %u SRV slots in use)", kSrvSlots - 1);
        return false;
    }

    D3D12_HEAP_PROPERTIES def_heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = UINT64(image.w);
    td.Height = UINT(image.h);
    td.DepthOrArraySize = 1;
    td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;  // ImageRGBA8 bytes are R, G, B, A in memory order
    td.SampleDesc.Count = 1;
    td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    ComPtr<ID3D12Resource> tex;
    if (FAILED(dev->CreateCommittedResource(&def_heap, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST,
                                            nullptr, IID_PPV_ARGS(&tex)))) {
        host_.Log("kit host: texture create failed (CreateCommittedResource %dx%d)", image.w, image.h);
        return false;
    }

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT rows = 0;
    UINT64 row_bytes = 0, total = 0;
    dev->GetCopyableFootprints(&td, 0, 1, 0, &fp, &rows, &row_bytes, &total);

    D3D12_HEAP_PROPERTIES up_heap{D3D12_HEAP_TYPE_UPLOAD};
    D3D12_RESOURCE_DESC bd{};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = total;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> upload;
    if (FAILED(dev->CreateCommittedResource(&up_heap, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                            nullptr, IID_PPV_ARGS(&upload)))) {
        host_.Log("kit host: texture create failed (upload buffer, %llu bytes)", (unsigned long long)total);
        return false;
    }
    uint8_t* mapped = nullptr;
    D3D12_RANGE no_read{0, 0};
    if (FAILED(upload->Map(0, &no_read, reinterpret_cast<void**>(&mapped))) || !mapped) {
        host_.Log("kit host: texture create failed (Map)");
        return false;
    }
    const size_t src_pitch = size_t(image.w) * 4u;
    const auto* src = reinterpret_cast<const uint8_t*>(image.px.data());
    for (UINT y = 0; y < rows; ++y) {
        std::memcpy(mapped + fp.Offset + size_t(y) * fp.Footprint.RowPitch, src + size_t(y) * src_pitch, src_pitch);
    }
    upload->Unmap(0, nullptr);

    ID3D12CommandAllocator* alloc = host_.UploadAllocator();
    ID3D12GraphicsCommandList* cl = host_.UploadList();
    alloc->Reset();
    cl->Reset(alloc, nullptr);
    D3D12_TEXTURE_COPY_LOCATION dst{tex.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    dst.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION srcl{upload.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    srcl.PlacedFootprint = fp;
    cl->CopyTextureRegion(&dst, 0, 0, 0, &srcl, nullptr);
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {tex.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COPY_DEST,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE};
    cl->ResourceBarrier(1, &b);
    if (FAILED(cl->Close())) {
        host_.Log("kit host: texture create failed (command list)");
        return false;
    }
    ID3D12CommandList* lists[] = {cl};
    host_.Queue()->ExecuteCommandLists(1, lists);
    host_.WaitGpu();  // the upload buffer is released when this function returns

    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Texture2D.MipLevels = 1;
    dev->CreateShaderResourceView(tex.Get(), &sd, host_.SrvCpu(slot));

    res_[slot] = std::move(tex);
    // imgui_impl_dx12 (v1.91.0) reads ImTextureID back as D3D12_GPU_DESCRIPTOR_HANDLE::ptr (see its
    // RenderDrawData: texture_handle.ptr = (UINT64)pcmd->GetTexID()), the same packing it uses for the font.
    out.id = (ImTextureID)(uintptr_t)host_.SrvGpu(slot).ptr;
    out.w = image.w;
    out.h = image.h;
    out.slot = slot;
    return true;
}

void D3D12Textures::Destroy(Texture& texture) {
    if (texture.slot > 0 && texture.slot < kSrvSlots && res_[texture.slot] && texture.Valid()) {
        host_.WaitGpu();
        res_[texture.slot].Reset();
    }
    texture = Texture{};
}

// ---- Window ---------------------------------------------------------------------------------------------

LRESULT Host::HitTest(HWND h, LPARAM lp) const {
    POINT pt{LONG(short(LOWORD(lp))), LONG(short(HIWORD(lp)))};  // screen coordinates
    if (!ScreenToClient(h, &pt)) return HTCLIENT;
    if (cfg_.resizable && !IsZoomed(h)) {
        RECT cr{};
        GetClientRect(h, &cr);
        const LONG edge = std::max<LONG>(4, LONG(std::lround(6.0f * scale_)));
        const bool l = pt.x < edge, r = pt.x >= cr.right - edge;
        const bool t = pt.y < edge, b = pt.y >= cr.bottom - edge;
        if (t && l) return HTTOPLEFT;
        if (t && r) return HTTOPRIGHT;
        if (b && l) return HTBOTTOMLEFT;
        if (b && r) return HTBOTTOMRIGHT;
        if (l) return HTLEFT;
        if (r) return HTRIGHT;
        if (t) return HTTOP;
        if (b) return HTBOTTOM;
    }
    const float x = float(pt.x), y = float(pt.y);
    if (!Inside(last_request_.drag_rect, x, y)) return HTCLIENT;
    for (const ImVec4& r : last_request_.no_drag_rects) {
        if (Inside(r, x, y)) return HTCLIENT;
    }
    return HTCAPTION;
}

LRESULT CALLBACK Host::WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        // Store the host before WM_NCCALCSIZE, which arrives during CreateWindowExW.
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(h, msg, wp, lp);
    }
    auto* self = reinterpret_cast<Host*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!self) return DefWindowProcW(h, msg, wp, lp);
    // Only while our Win32 backend is live: the current ImGui context is ours exactly then. The handler
    // returns 0 for everything except a WM_SETCURSOR it consumed, so the cases below still run.
    if (self->win32_backend_ && ImGui_ImplWin32_WndProcHandler(h, msg, wp, lp)) return 1;

    switch (msg) {
    case WM_NCCALCSIZE:
        if (self->cfg_.custom_frame) {
            // Client area = whole window; the UI draws its own title bar. A maximized (resizable) window
            // overhangs the monitor by its frame thickness, so pull the client rect back in.
            if (wp == TRUE && IsZoomed(h)) {
                auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                const UINT dpi = GetDpiForWindow(h);
                const int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                const int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                p->rgrc[0].left += fx;
                p->rgrc[0].right -= fx;
                p->rgrc[0].top += fy;
                p->rgrc[0].bottom -= fy;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST:
        if (self->cfg_.custom_frame) return self->HitTest(h, lp);
        break;
    case WM_CLOSE:
        // Alt+F4, taskbar or system-menu close. End the loop; the host destroys the window itself, so no
        // WM_DESTROY/WM_QUIT is produced here (the game creates its own window on this thread next).
        self->quit_ = true;
        self->closed_by_os_ = true;
        return 0;
    case WM_DPICHANGED:
        // Per-Monitor-V2: moved to a monitor with a different scale. Adopt the suggested window rect now;
        // fonts, style and swapchain are rebuilt on the render loop (never mid-frame). A forced scale keeps
        // both the scale and the pixel size.
        if (self->cfg_.forced_scale <= 0.0f) {
            self->pending_dpi_ = HIWORD(wp);
            if (const RECT* r = reinterpret_cast<const RECT*>(lp)) {
                SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED && self->swap_) self->pending_resize_ = true;
        break;
    case WM_GETMINMAXINFO:
        if (self->cfg_.resizable) {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = LONG(std::lround(float(std::max(self->cfg_.min_width_dp, 1)) * self->scale_));
            mmi->ptMinTrackSize.y = LONG(std::lround(float(std::max(self->cfg_.min_height_dp, 1)) * self->scale_));
            return 0;
        }
        break;
    case WM_ENTERSIZEMOVE:
        self->in_size_move_ = true;
        SetTimer(h, kSizeMoveTimerId, kSizeMoveTimerMs, nullptr);
        return 0;
    case WM_EXITSIZEMOVE:
        self->in_size_move_ = false;
        KillTimer(h, kSizeMoveTimerId);
        return 0;
    case WM_TIMER:
        if (wp == kSizeMoveTimerId) {
            self->SizeMoveTick();
            return 0;
        }
        break;
    case WM_DESTROY:
        // Programmatic teardown never posts WM_QUIT. An unexpected destroy ends the loop as an OS close;
        // the window is gone, so teardown must not destroy it again.
        if (!self->programmatic_destroy_) {
            self->quit_ = true;
            self->closed_by_os_ = true;
            self->hwnd_ = nullptr;
        }
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

bool Host::CreateWindowAndFrame() {
    class_name_ = Utf8ToWide(cfg_.window_class);
    if (class_name_.empty()) class_name_ = L"UiKitLauncherWnd";

    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst_;
    wc.hIcon = LoadIconW(inst_, MAKEINTRESOURCEW(cfg_.icon_resource_id));
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW, with or without UNICODE defined
    wc.lpszClassName = class_name_.c_str();
    if (!RegisterClassExW(&wc)) {
        // A previous run that could not unregister (or another module) owns the name: try once more.
        UnregisterClassW(class_name_.c_str(), inst_);
        if (!RegisterClassExW(&wc)) {
            Log("kit host: RegisterClassExW failed (error %lu)", GetLastError());
            return false;
        }
    }
    class_registered_ = true;

    const UINT dpi = PrimaryMonitorDpi();
    scale_ = AutoScale(dpi);

    // WS_OVERLAPPED | WS_CAPTION keeps DWM's shadow, Aero snap, rcWork maximize bounds, Alt+Space and the
    // taskbar menu; WM_NCCALCSIZE removes the visible frame when custom_frame is enabled.
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    if (cfg_.resizable) style |= WS_THICKFRAME | WS_MAXIMIZEBOX;

    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi)) work = mi.rcWork;
    const LONG work_w = std::max<LONG>(1, work.right - work.left);
    const LONG work_h = std::max<LONG>(1, work.bottom - work.top);

    // Frame thickness of a captioned window (zero with the custom frame: client == window).
    LONG frame_w = 0, frame_h = 0;
    if (!cfg_.custom_frame) {
        RECT fr{0, 0, 100, 100};
        AdjustWindowRectExForDpi(&fr, style, FALSE, 0, dpi);
        frame_w = (fr.right - fr.left) - 100;
        frame_h = (fr.bottom - fr.top) - 100;
    }
    // A saved placement replaces the default size (and below, the position) of a resizable window.
    const bool restore = cfg_.resizable && cfg_.placement.valid;
    const int want_w_dp = (restore && cfg_.placement.width_dp > 0) ? cfg_.placement.width_dp : cfg_.width_dp;
    const int want_h_dp = (restore && cfg_.placement.height_dp > 0) ? cfg_.placement.height_dp : cfg_.height_dp;
    LONG cw = std::max<LONG>(1, LONG(std::lround(float(std::max(want_w_dp, 1)) * scale_)));
    LONG ch = std::max<LONG>(1, LONG(std::lround(float(std::max(want_h_dp, 1)) * scale_)));
    const LONG max_cw = std::max<LONG>(1, work_w - frame_w);
    const LONG max_ch = std::max<LONG>(1, work_h - frame_h);
    if (cw > max_cw || ch > max_ch) {
        Log("kit host: %ldx%ld client does not fit the %ldx%ld work area; clamped (scale stays %.2f)", cw, ch,
            work_w, work_h, double(scale_));
        cw = std::min(cw, max_cw);
        ch = std::min(ch, max_ch);
    }
    const LONG ww = cw + frame_w;
    const LONG wh = ch + frame_h;
    const LONG x = work.left + std::max<LONG>(0, (work_w - ww) / 2);
    const LONG y = work.top + std::max<LONG>(0, (work_h - wh) / 2);

    const std::wstring title = Utf8ToWide(cfg_.title_utf8);
    hwnd_ = CreateWindowExW(0, class_name_.c_str(), title.c_str(), style, x, y, ww, wh, nullptr, nullptr, inst_, this);
    if (!hwnd_) {
        Log("kit host: CreateWindowExW failed (error %lu)", GetLastError());
        return false;
    }
    frame_w_ = frame_w;
    frame_h_ = frame_h;
    if (restore && cfg_.placement.has_position) {
        // Only where the title bar would still be reachable: the middle of the window's top strip must lie on
        // a connected monitor. Moving onto a monitor with another DPI resizes the window through WM_DPICHANGED.
        const POINT grab{cfg_.placement.x + ww / 2, cfg_.placement.y + std::max<LONG>(8, LONG(std::lround(16.0f * scale_)))};
        if (MonitorFromPoint(grab, MONITOR_DEFAULTTONULL) != nullptr) {
            SetWindowPos(hwnd_, nullptr, cfg_.placement.x, cfg_.placement.y, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        } else {
            Log("kit host: saved window position is off screen; opening centred");
        }
    }

    if (cfg_.custom_frame) {
        dwmapi_ = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dwmapi_) {
            auto extend = reinterpret_cast<DwmExtendFrameFn>(
                reinterpret_cast<void*>(GetProcAddress(dwmapi_, "DwmExtendFrameIntoClientArea")));
            auto set_attr = reinterpret_cast<DwmSetWindowAttributeFn>(
                reinterpret_cast<void*>(GetProcAddress(dwmapi_, "DwmSetWindowAttribute")));
            // One pixel of DWM frame is enough for the system shadow; the swapchain covers it.
            const DwmMargins m{0, 0, 1, 0};
            if (extend) extend(hwnd_, &m);
            if (set_attr) {
                const int round = kDwmCornerRound;  // ignored (E_INVALIDARG) before Windows 11
                set_attr(hwnd_, kDwmWindowCornerPreference, &round, sizeof(round));
                const BOOL dark = TRUE;  // dark 1 px border on Windows 11 instead of a light one
                set_attr(hwnd_, kDwmUseImmersiveDarkMode, &dark, sizeof(dark));
            }
        } else {
            Log("kit host: dwmapi.dll unavailable; borderless window without shadow/rounded corners");
        }
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }

    RECT cr{};
    GetClientRect(hwnd_, &cr);
    width_ = uint32_t(std::max<LONG>(1, cr.right - cr.left));
    height_ = uint32_t(std::max<LONG>(1, cr.bottom - cr.top));
    return true;
}

bool Host::CreateDevice() {
    ComPtr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
        Log("kit host: CreateDXGIFactory2 failed");
        return false;
    }
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev_)))) {
        Log("kit host: D3D12CreateDevice failed");
        return false;
    }
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(dev_->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue_)))) {
        Log("kit host: CreateCommandQueue failed");
        return false;
    }
    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width = width_;
    scd.Height = height_;
    scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.BufferCount = kBuffers;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.SampleDesc.Count = 1;
    {
        ComPtr<IDXGISwapChain1> sc1;
        if (FAILED(factory->CreateSwapChainForHwnd(queue_.Get(), hwnd_, &scd, nullptr, nullptr, &sc1)) ||
            FAILED(sc1.As(&swap_))) {
            Log("kit host: CreateSwapChainForHwnd failed (%ux%u)", width_, height_);
            return false;
        }
        factory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
        // Drop local swapchain/factory references immediately so ShutdownD3D releases every COM object
        // before DestroyWindow.
    }
    factory.Reset();

    D3D12_DESCRIPTOR_HEAP_DESC rhd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kBuffers, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    D3D12_DESCRIPTOR_HEAP_DESC shd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSrvSlots,
                                   D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    if (FAILED(dev_->CreateDescriptorHeap(&rhd, IID_PPV_ARGS(&rtv_heap_))) ||
        FAILED(dev_->CreateDescriptorHeap(&shd, IID_PPV_ARGS(&srv_heap_)))) {
        Log("kit host: CreateDescriptorHeap failed");
        return false;
    }
    rtv_inc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    srv_inc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (uint32_t i = 0; i < kBuffers; ++i) {
        if (FAILED(swap_->GetBuffer(i, IID_PPV_ARGS(&bb_[i])))) {
            Log("kit host: swapchain GetBuffer(%u) failed", i);
            return false;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE rh = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        rh.ptr += size_t(i) * rtv_inc_;
        dev_->CreateRenderTargetView(bb_[i].Get(), nullptr, rh);
        if (FAILED(dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc_[i])))) {
            Log("kit host: CreateCommandAllocator failed");
            return false;
        }
    }
    if (FAILED(dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&upload_alloc_))) ||
        FAILED(dev_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc_[0].Get(), nullptr, IID_PPV_ARGS(&cl_))) ||
        FAILED(dev_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, upload_alloc_.Get(), nullptr,
                                       IID_PPV_ARGS(&upload_cl_)))) {
        Log("kit host: CreateCommandList failed");
        return false;
    }
    cl_->Close();
    upload_cl_->Close();
    if (FAILED(dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) {
        Log("kit host: CreateFence failed");
        return false;
    }
    fence_ev_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!fence_ev_) {
        Log("kit host: CreateEventW failed");
        return false;
    }
    return true;
}

// Reads back the finished back buffer (in the PRESENT state, before it is presented) and writes it as a BMP.
// GPU is idle on entry.
bool Host::CaptureBackbuffer(ID3D12Resource* src, const fs::path& bmp_path) {
    if (device_lost_ || !src || !dev_ || !swap_ || !queue_) return false;
    D3D12_RESOURCE_DESC rd = src->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT rows = 0;
    UINT64 row_sz = 0, total = 0;
    dev_->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &row_sz, &total);

    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC bd{};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = total;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> rb;
    if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                             IID_PPV_ARGS(&rb)))) {
        return false;
    }

    const uint32_t bi = swap_->GetCurrentBackBufferIndex();
    alloc_[bi]->Reset();
    cl_->Reset(alloc_[bi].Get(), nullptr);

    D3D12_RESOURCE_BARRIER b0{};
    b0.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b0.Transition = {src, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_PRESENT,
                     D3D12_RESOURCE_STATE_COPY_SOURCE};
    cl_->ResourceBarrier(1, &b0);

    D3D12_TEXTURE_COPY_LOCATION dl{rb.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    dl.PlacedFootprint = fp;
    D3D12_TEXTURE_COPY_LOCATION sl{src, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    cl_->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);

    D3D12_RESOURCE_BARRIER b1 = b0;
    b1.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b1.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cl_->ResourceBarrier(1, &b1);
    cl_->Close();

    ID3D12CommandList* lists[] = {cl_.Get()};
    queue_->ExecuteCommandLists(1, lists);
    WaitGpu();

    uint8_t* ptr = nullptr;
    D3D12_RANGE rr{0, size_t(total)};
    if (FAILED(rb->Map(0, &rr, reinterpret_cast<void**>(&ptr))) || !ptr) return false;
    const bool ok = WriteBmp32(bmp_path, uint32_t(rd.Width), uint32_t(rd.Height), ptr, fp.Footprint.RowPitch,
                               false /* B8G8R8A8 */, true);
    D3D12_RANGE none{0, 0};
    rb->Unmap(0, &none);
    return ok;
}

// Resizes the swapchain to w x h and recreates the backbuffer RTVs. GPU must be idle.
void Host::ResizeSwapchain(uint32_t w, uint32_t h) {
    if (device_lost_ || !swap_ || !dev_ || !rtv_heap_) return;
    for (auto& b : bb_) b.Reset();
    auto fail_device = [&](const char* step, HRESULT hr) {
        Log("kit host: swapchain %s(%ux%u) failed (0x%08lX, reason 0x%08lX); closing the window",
            step, w, h, (unsigned long)hr, (unsigned long)dev_->GetDeviceRemovedReason());
        device_lost_ = true;
        quit_ = true;
        if (in_size_move_ && hwnd_) {
            KillTimer(hwnd_, kSizeMoveTimerId);
            SendMessageW(hwnd_, WM_CANCELMODE, 0, 0);
        }
    };
    const HRESULT resize_hr = swap_->ResizeBuffers(kBuffers, w, h, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
    if (FAILED(resize_hr)) {
        fail_device("ResizeBuffers", resize_hr);
        return;
    }
    width_ = w;
    height_ = h;
    for (uint32_t i = 0; i < kBuffers; ++i) {
        const HRESULT buf_hr = swap_->GetBuffer(i, IID_PPV_ARGS(&bb_[i]));
        if (FAILED(buf_hr) || !bb_[i]) {
            for (auto& b : bb_) b.Reset();
            fail_device("GetBuffer", buf_hr);
            return;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE rh = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        rh.ptr += size_t(i) * rtv_inc_;
        dev_->CreateRenderTargetView(bb_[i].Get(), nullptr, rh);
    }
}

// Deferred DPI / size change, run on the loop between frames (never mid-frame).
void Host::Rebuild() {
    const UINT dpi = pending_dpi_;
    pending_dpi_ = 0;
    pending_resize_ = false;
    const float new_scale = (dpi != 0) ? AutoScale(dpi) : scale_;
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    const uint32_t cw = uint32_t(std::max<LONG>(1, cr.right - cr.left));
    const uint32_t ch = uint32_t(std::max<LONG>(1, cr.bottom - cr.top));
    const bool scale_changed = std::fabs(new_scale - scale_) > 0.01f;
    const bool size_changed = cw != width_ || ch != height_;
    if (!scale_changed && !size_changed) return;

    WaitGpu();
    // The font atlas changes only with the scale: release the backend's font texture and pipeline objects
    // *before* the game rebuilds the atlas and recreate them after. A size-only change keeps them, so
    // dragging a border stays cheap.
    if (scale_changed) ImGui_ImplDX12_InvalidateDeviceObjects();
    if (size_changed) ResizeSwapchain(cw, ch);
    if (device_lost_) return;
    scale_ = new_scale;
    if (cb_.setup) {
        const ImVec2 size = ImVec2(float(width_), float(height_));
        cb_.setup(SetupContext{ImGui::GetIO(), scale_, size, textures_, false, size, scale_changed});
    }
    if (scale_changed) ImGui_ImplDX12_CreateDeviceObjects();
    if (scale_changed || !in_size_move_) Log("kit host: rebuild -> scale %.2f, %ux%u", double(scale_), width_, height_);
}

// Records where the window is while it is neither maximized nor minimized (the "normal" placement).
void Host::UpdatePlacement() {
    if (!hwnd_ || IsZoomed(hwnd_) || IsIconic(hwnd_) || scale_ <= 0.0f) return;
    RECT wr{}, cr{};
    if (!GetWindowRect(hwnd_, &wr) || !GetClientRect(hwnd_, &cr)) return;
    placement_.valid = true;
    placement_.has_position = true;
    placement_.x = int(wr.left);
    placement_.y = int(wr.top);
    placement_.width_dp = int(std::lround(float(cr.right - cr.left) / scale_));
    placement_.height_dp = int(std::lround(float(cr.bottom - cr.top) / scale_));
}

// One step of the drag-time timer: adopt a new size or scale and draw, exactly as the frame loop would.
void Host::SizeMoveTick() {
    if (!loop_running_ || in_frame_ || quit_ || !hwnd_ || IsIconic(hwnd_)) return;
    const bool changed = pending_dpi_ != 0 || pending_resize_;
    if (changed) Rebuild();
    if (changed || ui_kit::motion::AnyActive()) RenderFrame();
}

void Host::ReportPerf(bool final_report) {
    if (!cfg_.perf_log) return;
    if (perf_frames_ > 0) {
        const double n = double(perf_frames_);
        Log("kit host perf: %u frames: build %.3f ms, record+execute %.3f ms, present+wait %.3f ms; %u idle iterations",
            perf_frames_, perf_build_ms_ / n, perf_record_ms_ / n, perf_present_ms_ / n, perf_idle_);
    } else if (perf_idle_ > 0) {
        Log("kit host perf: 0 frames; %u idle iterations", perf_idle_);
    }
    if (final_report) {
        Log("kit host perf: total %u frames rendered, %llu idle iterations, %.2f s open", frames_rendered_,
            (unsigned long long)total_idle_, std::chrono::duration<double>(Clock::now() - t_open_).count());
    }
    perf_build_ms_ = perf_record_ms_ = perf_present_ms_ = 0.0;
    perf_frames_ = 0;
    perf_idle_ = 0;
}

void Host::RenderFrame() {
    if (device_lost_ || !bb_[0] || !bb_[1]) return;
    in_frame_ = true;
    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
    if (capture_mode_) ImGui::GetIO().SetAppAcceptingEvents(true);  // the game's callbacks may queue input
    if (cb_.before_new_frame) cb_.before_new_frame(ImGui::GetIO());  // after the backends, before NewFrame
    // A capture must not depend on how long each frame took (key repeat, tooltip delays, caret blink).
    const bool want_bmp = !cfg_.capture_bmp.empty() && !bmp_done_;
    if (seq_capture_ || want_bmp) ImGui::GetIO().DeltaTime = kCaptureDeltaS;
    ImGui::NewFrame();

    const Clock::time_point now = Clock::now();
    Frame f{};
    f.index = frames_rendered_;
    f.elapsed_s = std::chrono::duration<double>(now - t_open_).count();
    f.delta_s = frames_rendered_ == 0 ? 0.0 : std::chrono::duration<double>(now - t_last_frame_).count();
    f.scale = scale_;
    f.size_px = ImVec2(float(width_), float(height_));
    f.display_size = f.size_px;  // client pixels are Dear ImGui display coordinates on this host
    f.textures = &textures_;
    f.native_window = hwnd_;
    f.maximized = IsZoomed(hwnd_) != FALSE;
    UpdatePlacement();
    f.placement = placement_;
    f.placement.maximized = f.maximized;
    t_last_frame_ = now;

    const Clock::time_point t_build = Clock::now();
    WindowRequest req = cb_.frame ? cb_.frame(f) : WindowRequest{};
    ImGui::Render();
    if (capture_mode_) ImGui::GetIO().SetAppAcceptingEvents(false);
    const Clock::time_point t_record = Clock::now();

    const uint32_t bi = swap_->GetCurrentBackBufferIndex();
    alloc_[bi]->Reset();
    cl_->Reset(alloc_[bi].Get(), nullptr);

    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {bb_[bi].Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_PRESENT,
                    D3D12_RESOURCE_STATE_RENDER_TARGET};
    cl_->ResourceBarrier(1, &b);

    D3D12_CPU_DESCRIPTOR_HANDLE rh = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    rh.ptr += size_t(bi) * rtv_inc_;
    const float clear[4] = {cfg_.clear_rgb[0], cfg_.clear_rgb[1], cfg_.clear_rgb[2], 1.0f};
    cl_->ClearRenderTargetView(rh, clear, 0, nullptr);
    cl_->OMSetRenderTargets(1, &rh, FALSE, nullptr);
    ID3D12DescriptorHeap* heaps[] = {srv_heap_.Get()};
    cl_->SetDescriptorHeaps(1, heaps);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), cl_.Get());

    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cl_->ResourceBarrier(1, &b);
    cl_->Close();

    ID3D12CommandList* lists[] = {cl_.Get()};
    queue_->ExecuteCommandLists(1, lists);

    // Captures read the finished back buffer before it is presented: a flip-discard swap chain does not
    // guarantee its contents afterwards. The sequence and the single BMP are independent; the loop ends when
    // every requested capture is done.
    const uint32_t frame_no = frames_rendered_ + 1;
    const bool seq_now = seq_capture_ && !seq_done_;
    const bool bmp_now = want_bmp && frame_no >= std::max<uint32_t>(1, cfg_.capture_after_frames);
    if (seq_now || bmp_now) {
        WaitGpu();
        if (seq_now) {
            const uint32_t index = frame_no - 1;
            if (!CaptureBackbuffer(bb_[bi].Get(), SequenceFramePath(cfg_.capture_seq_dir, index))) {
                if (seq_ok_) Log("kit host: sequence capture of frame %u failed", index);
                seq_ok_ = false;
            }
            if (frame_no >= cfg_.capture_seq_frames) {
                seq_done_ = true;
                Log("kit host: captured %u-frame sequence (%ux%u, %s)", cfg_.capture_seq_frames, width_, height_,
                    seq_ok_ ? "ok" : "failed");
                if (cb_.on_captured) cb_.on_captured(cfg_.capture_seq_dir, int(width_), int(height_), seq_ok_);
            }
        }
        if (bmp_now) {
            const bool ok = CaptureBackbuffer(bb_[bi].Get(), cfg_.capture_bmp);
            bmp_done_ = true;
            Log("kit host: captured BMP (%ux%u, %s)", width_, height_, ok ? "ok" : "failed");
            if (cb_.on_captured) cb_.on_captured(cfg_.capture_bmp, int(width_), int(height_), ok);
        }
    }

    const Clock::time_point t_present = Clock::now();
    const HRESULT present_hr = swap_->Present(1, 0);
    if (present_hr == DXGI_ERROR_DEVICE_REMOVED || present_hr == DXGI_ERROR_DEVICE_RESET) {
        // Driver update, GPU reset or adapter removal: nothing more can be drawn with this device.
        Log("kit host: the graphics device was lost (Present 0x%08lX, reason 0x%08lX); closing the window",
            (unsigned long)present_hr, (unsigned long)dev_->GetDeviceRemovedReason());
        device_lost_ = true;
        quit_ = true;
    }
    WaitGpu();
    const Clock::time_point t_done = Clock::now();

    // Pacing fallback. Present normally waits for the display, and then this does nothing. It does not wait
    // during the first second or so after the window is shown, nor while the window is fully covered, the
    // display is asleep or the session is locked; a loop that still has a reason to draw (an animation, a
    // running update check) would then spin at around a thousand frames a second. So the frame rate is capped
    // at kPaceRateFactor times the refresh rate of the window's monitor: each frame spends one unit of a
    // budget that refills with time, and the loop sleeps when it is overdrawn. Captures run unpaced on purpose.
    if (!capture_mode_ && !device_lost_) {
        if (frames_rendered_ % kRefreshQueryFrames == 0) refresh_ms_ = MonitorRefreshMs(hwnd_);
        const Clock::time_point t_now = Clock::now();
        const double per_ms = kPaceRateFactor / refresh_ms_;  // budget gained per millisecond
        if (frames_rendered_ > 0) pace_budget_ = std::min(kPaceBurstFrames, pace_budget_ + Ms(t_now - t_pace_) * per_ms);
        t_pace_ = t_now;
        pace_budget_ -= 1.0;
        if (pace_budget_ < 0.0) Sleep(DWORD(std::ceil(-pace_budget_ / per_ms)));
    }

    ++frames_rendered_;
    perf_build_ms_ += Ms(t_record - t_build);
    perf_record_ms_ += Ms(t_present - t_record);
    perf_present_ms_ += Ms(t_done - t_present);
    if (++perf_frames_ >= kPerfWindow) ReportPerf(false);

    const bool capture_requested = seq_capture_ || !cfg_.capture_bmp.empty();
    if (capture_requested && (!seq_capture_ || seq_done_) && (cfg_.capture_bmp.empty() || bmp_done_)) quit_ = true;

    if (req.quit) quit_ = true;
    const bool minimize = req.minimize;
    const bool toggle_maximize = req.toggle_maximize && cfg_.resizable;
    last_request_ = std::move(req);
    in_frame_ = false;
    if (minimize && !quit_) {
        ShowWindow(hwnd_, SW_MINIMIZE);
    } else if (toggle_maximize && !quit_) {
        ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
    }
}

void Host::ShutdownD3D() {
    WaitGpu();
    if (fence_ev_) {
        CloseHandle(fence_ev_);
        fence_ev_ = nullptr;
    }
    fence_.Reset();
    upload_cl_.Reset();
    upload_alloc_.Reset();
    cl_.Reset();
    for (auto& a : alloc_) a.Reset();
    for (auto& b : bb_) b.Reset();
    textures_.ReleaseAll();
    srv_heap_.Reset();
    rtv_heap_.Reset();
    swap_.Reset();
    queue_.Reset();
    dev_.Reset();
}

void Host::DestroyHostWindow() {
    if (hwnd_) {
        programmatic_destroy_ = true;
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    // Explicitly drain any stray WM_QUIT messages from this UI thread's Win32 message queue so creating the
    // game window and entering its message loop never terminates on frame 0.
    MSG qmsg{};
    while (PeekMessageW(&qmsg, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE)) {
    }
    if (class_registered_) {
        UnregisterClassW(class_name_.c_str(), inst_);
        class_registered_ = false;
    }
    if (dwmapi_) {
        FreeLibrary(dwmapi_);
        dwmapi_ = nullptr;
    }
}

void Host::FailInit(const char* why) {
    Log("kit host: init failed (%s); nothing shown", why);
    if (dx12_backend_) ImGui_ImplDX12_Shutdown();
    if (win32_backend_) ImGui_ImplWin32_Shutdown();
    dx12_backend_ = win32_backend_ = false;
    if (imgui_ctx_) {
        ui_kit::ResetWidgets();
        ImGui::DestroyContext(imgui_ctx_);
        imgui_ctx_ = nullptr;
        ImGui::SetCurrentContext(prev_imgui_ctx_);
    }
    ui_kit::motion::Reset();
    ShutdownD3D();
    DestroyHostWindow();
}

RunResult Host::Run(bool* closed_by_os) {
    if (!CreateWindowAndFrame()) {
        FailInit("window");
        return RunResult::InitFailed;
    }
    if (!CreateDevice()) {
        FailInit("D3D12 device/swapchain");
        return RunResult::InitFailed;
    }

    IMGUI_CHECKVERSION();
    prev_imgui_ctx_ = ImGui::GetCurrentContext();
    imgui_ctx_ = ImGui::CreateContext();
    ImGui::SetCurrentContext(imgui_ctx_);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    // A capture must not depend on the desktop: where the pointer is or moves, which keys are down, when the
    // window gains focus. While capturing, Dear ImGui accepts input events only inside the game's callbacks
    // (the scripted pad), never from the window messages or the platform backend (see RenderFrame).
    capture_mode_ = !cfg_.capture_bmp.empty() || (!cfg_.capture_seq_dir.empty() && cfg_.capture_seq_frames > 0);
    if (capture_mode_) {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
        io.SetAppAcceptingEvents(false);
    }
    win32_backend_ = ImGui_ImplWin32_Init(hwnd_);
    if (!win32_backend_) {
        FailInit("ImGui Win32 backend");
        return RunResult::InitFailed;
    }
    // Slot 0 of the SRV heap is the font atlas; TextureBackend hands out 1..15.
    dx12_backend_ = ImGui_ImplDX12_Init(dev_.Get(), int(kBuffers), DXGI_FORMAT_B8G8R8A8_UNORM, srv_heap_.Get(),
                                        SrvCpu(0), SrvGpu(0));
    if (!dx12_backend_) {
        FailInit("ImGui DX12 backend");
        return RunResult::InitFailed;
    }

    // The game builds fonts, applies its style and creates textures here.
    if (cb_.setup) {
        const ImVec2 size = ImVec2(float(width_), float(height_));
        cb_.setup(SetupContext{io, scale_, size, textures_, true, size});
    }

    // A maximized start resizes the window here; the first loop iteration then rebuilds for the new size.
    UpdatePlacement();  // the normal placement is known even when the window opens maximized
    const bool open_maximized =
        cfg_.resizable && (cfg_.start_maximized || (cfg_.placement.valid && cfg_.placement.maximized));
    ShowWindow(hwnd_, open_maximized ? SW_SHOWMAXIMIZED : SW_SHOW);
    UpdateWindow(hwnd_);
    t_open_ = Clock::now();
    t_last_frame_ = t_open_;
    Log("kit host: opened Win32 D3D12 window (%ux%u, scale %.2f, %s frame)", width_, height_, double(scale_),
        cfg_.custom_frame ? "custom" : "system");
    if (cb_.on_opened) cb_.on_opened(int(width_), int(height_), scale_);

    seq_capture_ = !cfg_.capture_seq_dir.empty() && cfg_.capture_seq_frames > 0;
    const bool capture_pending = seq_capture_ || !cfg_.capture_bmp.empty();
    const bool always = cfg_.always_render || capture_pending;
    uint32_t frames_since_activity = 0;
    Clock::time_point t_activity = t_open_;

    loop_running_ = true;
    while (!quit_) {
        uint32_t dispatched = 0;
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                // Someone asked this thread to quit: treat it like an OS close. The message is consumed.
                quit_ = true;
                closed_by_os_ = true;
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            ++dispatched;
        }
        if (quit_ || !hwnd_) break;

        if (pending_dpi_ != 0 || pending_resize_) Rebuild();

        if (IsIconic(hwnd_)) {
            // Minimized: never render; wake for messages (restore) or every 100 ms.
            MsgWaitForMultipleObjectsEx(0, nullptr, kIdleWaitMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            ++perf_idle_;
            ++total_idle_;
            continue;
        }

        const bool activity = dispatched > 0 || ImGui::IsAnyMouseDown() || io.WantTextInput ||
                              ui_kit::motion::AnyActive() || (cb_.needs_frame && cb_.needs_frame());
        if (activity) {
            frames_since_activity = 0;
            t_activity = Clock::now();
        }
        // Dear ImGui shows a tooltip only after its hover / focus delay has passed in rendered frames, so keep
        // rendering for a short while after the last input while an item is hovered or holds visible focus.
        const bool tooltip_wait = (ImGui::IsAnyItemHovered() || (io.NavVisible && ImGui::IsAnyItemFocused())) &&
                                  std::chrono::duration<double>(Clock::now() - t_activity).count() < kTooltipSettleS;
        if (!always && !activity && !tooltip_wait && frames_since_activity >= kSettleFrames) {
            const bool pad = cb_.pad_connected && cb_.pad_connected();
            MsgWaitForMultipleObjectsEx(0, nullptr, pad ? kPadWaitMs : kIdleWaitMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            ++perf_idle_;
            ++total_idle_;
            continue;
        }

        RenderFrame();
        if (frames_since_activity < kSettleFrames) ++frames_since_activity;
    }

    loop_running_ = false;
    if (hwnd_) KillTimer(hwnd_, kSizeMoveTimerId);
    ReportPerf(true);

    // ---- Teardown (order fixed real bugs; keep it) ----------------------------------------------------
    // 1. The game releases its textures and cancels pending input while ImGui and the device are alive.
    if (cb_.on_before_teardown) cb_.on_before_teardown(textures_);
    // 2. Nothing may be in flight when resources go away.
    WaitGpu();
    // 3. Textures the game forgot.
    if (const uint32_t live = textures_.LiveCount()) {
        Log("kit host: releasing %u texture(s) still alive at teardown", live);
        textures_.ReleaseAll();
    }
    // 4. Backends, then the context (the Win32 backend still needs the window).
    ImGui_ImplDX12_Shutdown();
    ImGui_ImplWin32_Shutdown();
    dx12_backend_ = win32_backend_ = false;
    ui_kit::ResetWidgets();   // release ImGui-allocated splitter buffers and clear draw-list pointers before DestroyContext
    ImGui::DestroyContext(imgui_ctx_);
    imgui_ctx_ = nullptr;
    ImGui::SetCurrentContext(prev_imgui_ctx_);
    ui_kit::motion::Reset();  // tween state is keyed by ImGuiIDs of the context just destroyed
    // 5. Every D3D object, so no swapchain or factory reference outlives the window.
    ShutdownD3D();
    // 6. DestroyWindow marked as programmatic (WM_DESTROY posts no WM_QUIT), drain WM_QUIT, unregister.
    DestroyHostWindow();

    Log("kit host: closed (%u frames, %s)", frames_rendered_, closed_by_os_ ? "closed by OS" : "UI request");
    if (closed_by_os) *closed_by_os = closed_by_os_;
    return device_lost_ ? RunResult::DeviceLost : RunResult::Completed;
}

}  // namespace

RunResult Run(const Config& config, const Callbacks& callbacks, void* native_instance, bool* closed_by_os) {
    if (closed_by_os) *closed_by_os = false;
    HINSTANCE inst = native_instance ? static_cast<HINSTANCE>(native_instance) : GetModuleHandleW(nullptr);
    Host host(config, callbacks, inst);
    return host.Run(closed_by_os);
}

}  // namespace ui_kit::host

#endif  // _WIN32
