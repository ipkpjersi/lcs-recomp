#pragma once
// Every option of the F10 menu and of the main menu's Options (lcs_settings.hpp), with the Controls tab's key capture.
// Shared by the menus on DX12 (lcs_imgui_menu.cpp) and on Vulkan (lcs_imgui_menu_vulkan.cpp). All of it runs on the
// thread that draws the menus, inside a Dear ImGui frame.

namespace lcs {

// Declares the options (opts::declare), once, before a menu draws them.
void settings_list_register();

// A key button of the Controls tab was used: the next key or mouse button held is its new binding, Esc cancels.
[[nodiscard]] bool settings_key_capturing() noexcept;
// Each frame while F10's menu or the main menu's Options is open.
void settings_key_capture_poll();
// Each frame while neither is open.
void settings_key_capture_cancel() noexcept;

// LCS_TEST_MENU=1: opens F10's menu after 25 s and steps through its pages, for screenshots in unattended runs.
void settings_test_menu_step();

}  // namespace lcs
