// The menus' connection to the window and to the frame. Windows: the settings menu (F10's options window) and
// everything else drawn with Dear ImGui, on DX12. Elsewhere: the main menu, the save list, the pause menu, the settings
// menu and the trainer's line of text, on Vulkan, with the window's input from SDL (the simple overlay of
// lcs_display_menu.cpp is left for a window without Vulkan).
#pragma once

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include "imgui.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace lcs {

// Window thread: passes a message on for the render thread. Dear ImGui's input is not thread-safe, so it is replayed
// on the thread that draws. True when the menu takes this message from the game.
bool imgui_menu_note_message(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept;

// Render thread, inside the frame: a texture for the draw list, kept until the program ends. Null if that fails.
ImTextureID imgui_menu_upload_rgba(std::uint32_t width, std::uint32_t height, const std::vector<std::byte> &rgba) noexcept;
// A plain font for long text. Dear ImGui's own if the system's can't be read.
[[nodiscard]] ImFont *imgui_menu_regular_font() noexcept;

// GE worker thread, with the back buffer bound as the render target, once per presented frame.
void imgui_menu_record(ID3D12Device *device, ID3D12CommandQueue *queue, ID3D12GraphicsCommandList *list, HWND window,
                       DXGI_FORMAT format, UINT frames_in_flight) noexcept;

}  // namespace lcs

#else

#include <SDL.h>
#include <vulkan/vulkan.h>

#include "imgui.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace lcs {

// The game's Vulkan device and the pass that draws its frame onto the window's image, which the menus draw into last.
struct ImguiVulkanTarget {
    VkInstance instance{VK_NULL_HANDLE};
    VkPhysicalDevice physical{VK_NULL_HANDLE};
    VkDevice device{VK_NULL_HANDLE};
    std::uint32_t queue_family{};
    VkQueue queue{VK_NULL_HANDLE};
    VkRenderPass render_pass{VK_NULL_HANDLE};  // one colour attachment, one sample, subpass 0
    std::uint32_t image_count{};               // at least the frames that can be in flight, plus one
    std::uint32_t width{}, height{};           // the window's image, in pixels
};

// Window thread, for each SDL event: kept for the render thread while a menu is on screen, as on Windows, since Dear
// ImGui's input is not thread-safe. The game still gets the event too.
void imgui_menu_note_event(const SDL_Event &event) noexcept;
// Window thread: the window's size in SDL's units, which the mouse's position is in.
void imgui_menu_note_window_size(int width, int height) noexcept;

// Render thread, inside the frame: a texture for the draw list, kept until the program ends. Null if that fails.
ImTextureID imgui_menu_upload_rgba(std::uint32_t width, std::uint32_t height, const std::vector<std::byte> &rgba) noexcept;
// A plain font for long text. Dear ImGui's own if the system's can't be read.
[[nodiscard]] ImFont *imgui_menu_regular_font() noexcept;

// Render thread: true when a menu is on screen, so the frame has something of Dear ImGui's to draw.
[[nodiscard]] bool imgui_menu_wanted() noexcept;
// Any thread: Dear ImGui's Vulkan setup failed, so F10 has the simple overlay instead.
[[nodiscard]] bool imgui_menu_failed() noexcept;
// Render thread, inside `target.render_pass` on `command`, with the renderer's lock held, once per presented frame.
void imgui_menu_record(const ImguiVulkanTarget &target, VkCommandBuffer command) noexcept;

}  // namespace lcs

#endif
