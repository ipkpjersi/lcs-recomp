#include "lcs_imgui_menu.hpp"

#if defined(_WIN32)

#include "display_window.hpp"
#include "lcs_display_menu.hpp"
#include "lcs_frontend_menu.hpp"
#include "lcs_menu.hpp"
#include "lcs_frontend_music.hpp"
#include "lcs_frontend_options.hpp"
#include "lcs_pause_menu.hpp"
#include "lcs_radio_wheel.hpp"
#include "lcs_weapon_wheel.hpp"
#include "lcs_render_config.hpp"
#include "lcs_texture_pack.hpp"
#include "lcs_trainer.hpp"
#include "lcs_settings.hpp"
#include "lcs_settings_list.hpp"
#include "lcs_settings_menu.hpp"

#include "imgui.h"
#include "backends/imgui_impl_dx12.h"
#include "backends/imgui_impl_win32.h"

#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace lcs {
namespace {

using Microsoft::WRL::ComPtr;

struct QueuedMessage {
    HWND window;
    UINT message;
    WPARAM wparam;
    LPARAM lparam;
};

std::mutex g_queue_mutex;
std::vector<QueuedMessage> g_queue;
ComPtr<ID3D12DescriptorHeap> g_heap;
ID3D12Device *g_device = nullptr;
UINT g_heap_next = 0u;
UINT g_heap_stride = 0u;
bool g_initialized = false;
bool g_failed = false;
bool g_was_open = false;
// Every picture the menus show takes one (fonts, the main menu's painting, the wheels' icons and logos, save icons),
// and Dear ImGui frees and takes them again as its font atlas grows. Freed ones are used again.
constexpr UINT kHeapSize = 1024u;
std::vector<UINT> g_heap_free;
ImFont *g_regular_font = nullptr;

void alloc_descriptor(ImGui_ImplDX12_InitInfo *, D3D12_CPU_DESCRIPTOR_HANDLE *cpu, D3D12_GPU_DESCRIPTOR_HANDLE *gpu) {
    UINT index = 0u;
    if (!g_heap_free.empty()) {
        index = g_heap_free.back();
        g_heap_free.pop_back();
    } else if (g_heap_next < kHeapSize) {
        index = g_heap_next++;
    } else {
        // Full: the oldest is taken over, and one picture may then show another's.
        static bool logged = false;
        if (!logged) std::cerr << "[menu] all " << kHeapSize << " picture slots are in use\n";
        logged = true;
        index = g_heap_next++ % kHeapSize;
    }
    *cpu = g_heap->GetCPUDescriptorHandleForHeapStart();
    *gpu = g_heap->GetGPUDescriptorHandleForHeapStart();
    cpu->ptr += static_cast<SIZE_T>(index) * g_heap_stride;
    gpu->ptr += static_cast<UINT64>(index) * g_heap_stride;
}

void free_descriptor(ImGui_ImplDX12_InitInfo *, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
    if (g_heap == nullptr || g_heap_stride == 0u) return;
    const SIZE_T start = g_heap->GetCPUDescriptorHandleForHeapStart().ptr;
    if (cpu.ptr < start) return;
    const auto index = static_cast<UINT>((cpu.ptr - start) / g_heap_stride);
    if (index < kHeapSize) g_heap_free.push_back(index);
}

bool initialize(ID3D12Device *device, ID3D12CommandQueue *queue, HWND window, DXGI_FORMAT format, UINT frames) {
    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    desc.NumDescriptors = kHeapSize;
    desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&g_heap)))) return false;
    g_heap_stride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    // The window belongs to the game thread: leave the cursor to window_proc.
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ImGui::StyleColorsDark();
    // The menu's font stays the default: this one is added after it.
    g_regular_font = io.Fonts->AddFontDefault();
    std::error_code font_error;
    const char *const regular = "C:/Windows/Fonts/arialbd.ttf";
    if (std::filesystem::is_regular_file(regular, font_error)) {
        if (ImFont *loaded = io.Fonts->AddFontFromFileTTF(regular)) g_regular_font = loaded;
    }
    if (!ImGui_ImplWin32_Init(window)) return false;
    ImGui_ImplDX12_InitInfo info;
    info.Device = device;
    info.CommandQueue = queue;
    info.NumFramesInFlight = static_cast<int>(frames);
    info.RTVFormat = format;
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.SrvDescriptorHeap = g_heap.Get();
    info.SrvDescriptorAllocFn = alloc_descriptor;
    info.SrvDescriptorFreeFn = free_descriptor;
    if (!ImGui_ImplDX12_Init(&info)) return false;
    settings_list_register();
    return true;
}

bool is_input_message(UINT message) {
    return (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) || (message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
           message == WM_KILLFOCUS || message == WM_SETFOCUS || message == WM_MOUSELEAVE || message == WM_INPUTLANGCHANGE;
}

}  // namespace

ImFont *imgui_menu_regular_font() noexcept { return g_regular_font; }

ImTextureID imgui_menu_upload_rgba(std::uint32_t width, std::uint32_t height, const std::vector<std::byte> &rgba) noexcept {
    if (g_device == nullptr || g_heap == nullptr || rgba.size() < static_cast<std::size_t>(width) * height * 4u) return ImTextureID{};
    const D3D12_HEAP_PROPERTIES heap = g_device->GetCustomHeapProperties(0u, D3D12_HEAP_TYPE_UPLOAD);
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1u;
    desc.MipLevels = 1u;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1u;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    ComPtr<ID3D12Resource> texture;
    if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture)))) return ImTextureID{};
    if (FAILED(texture->Map(0u, nullptr, nullptr))) return ImTextureID{};
    const HRESULT written = texture->WriteToSubresource(0u, nullptr, rgba.data(), width * 4u, width * height * 4u);
    texture->Unmap(0u, nullptr);
    if (FAILED(written)) return ImTextureID{};
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
    alloc_descriptor(nullptr, &cpu, &gpu);
    g_device->CreateShaderResourceView(texture.Get(), nullptr, cpu);
    static std::vector<ComPtr<ID3D12Resource>> kept;
    kept.push_back(std::move(texture));
    return static_cast<ImTextureID>(gpu.ptr);
}

bool imgui_menu_note_message(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
    const bool menu = host_settings_open() || frontend_menu_active() || pause_menu_visible();
    // Dear ImGui captures the mouse on a button press and lets go on its release, but a press that closes the menu (a
    // save slot, a main menu item) is released after the menu is gone. Without that release the capture stayed, so
    // Windows sent no WM_SETCURSOR (the arrow stayed over the game until Alt-Tab) and Dear ImGui still thought the
    // button was down (the next menu missed its first click). So the capture is let go of here, and the release still
    // goes to Dear ImGui, for when it next draws.
    const bool button_up = message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP || message == WM_XBUTTONUP;
    const bool late_release = !menu && button_up && GetCapture() == window;
    if ((!menu && !late_release) || !is_input_message(message)) return false;
    try {
        std::lock_guard lock(g_queue_mutex);
        // A menu that is not drawing cannot drain this.
        if (g_queue.size() < 4096u) g_queue.push_back({window, message, wparam, lparam});
    } catch (...) {
    }
    if (late_release) {
        ReleaseCapture();
        return false;  // the game sees the release too
    }
    return (message >= WM_KEYFIRST && message <= WM_KEYLAST) || (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST);
}

void imgui_menu_record(ID3D12Device *device, ID3D12CommandQueue *queue, ID3D12GraphicsCommandList *list, HWND window,
                       DXGI_FORMAT format, UINT frames_in_flight) noexcept {
    if (g_failed) return;
    static const bool test_enabled = std::getenv("LCS_TEST_MENU") != nullptr;
    const bool open = host_settings_open();
    const std::string overlay = trainer_overlay_text();
    const bool frontend = frontend_menu_active() || radio_wheel_open() || weapon_wheel_open() || lcs_menu_active();
    if (!open && !g_was_open && !test_enabled && overlay.empty() && !frontend) return;
    g_device = device;
    if (!g_initialized) {
        if (!initialize(device, queue, window, format, frames_in_flight)) {
            g_failed = true;
            return;
        }
        g_initialized = true;
    }

    std::vector<QueuedMessage> messages;
    {
        std::lock_guard lock(g_queue_mutex);
        messages.swap(g_queue);
    }
    for (const QueuedMessage &m : messages) ImGui_ImplWin32_WndProcHandler(m.window, m.message, m.wparam, m.lparam);

    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    settings_test_menu_step();
    const bool open_now = host_settings_open();
    opts::keys_captured = settings_key_capturing();
    if (open_now || frontend_options_is_open()) {
        settings_key_capture_poll();
    } else {
        settings_key_capture_cancel();
    }
    if (open_now && !g_was_open) opts::open_menu({});
    if (!open_now && g_was_open) opts::close_menu();
    frontend_menu_draw();
    radio_wheel_draw();
    weapon_wheel_draw();
    g_was_open = open_now;
    if (open_now && !opts::draw_menu()) {
        host_settings_handle(HostSettingsKey::Close);
        opts::close_menu();
        g_was_open = false;
    }
    if (!overlay.empty()) {
        ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, 12.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        ImGui::SetNextWindowBgAlpha(0.45f);
        ImGui::Begin("##trainer-overlay", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
        ImGui::TextUnformatted(overlay.c_str());
        ImGui::End();
    }
    ImGui::Render();
    ID3D12DescriptorHeap *heaps[]{g_heap.Get()};
    list->SetDescriptorHeaps(1u, heaps);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), list);
}

}  // namespace lcs

#endif
