// The menus on Vulkan: the main menu, the save list, the pause menu, the options window (F10) and the trainer's line of
// text, drawn with Dear ImGui into the pass that puts the game's frame on the window, with the window's input from SDL.
// Windows has lcs_imgui_menu.cpp instead (DX12 and Win32).
#include "lcs_imgui_menu.hpp"

#if !defined(_WIN32)

#include "lcs_display_menu.hpp"
#include "lcs_frontend_menu.hpp"
#include "lcs_frontend_options.hpp"
#include "lcs_pause_menu.hpp"
#include "lcs_settings.hpp"
#include "lcs_settings_list.hpp"
#include "lcs_settings_menu.hpp"
#include "lcs_trainer.hpp"

#include "imgui.h"
#include "backends/imgui_impl_vulkan.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

namespace lcs {
namespace {

std::mutex g_queue_mutex;
std::vector<SDL_Event> g_queue;
int g_window_width = 0;
int g_window_height = 0;
// The mouse buttons whose press went to the menus, so that their release does too.
std::uint32_t g_buttons_down = 0u;

// Read by the window thread too (imgui_menu_failed).
std::atomic<bool> g_failed{false};

// The rest belongs to the render thread, which holds the renderer's lock.
bool g_initialized = false;
bool g_was_open = false;  // the options window was open last frame
ImguiVulkanTarget g_target{};
VkRenderPass g_render_pass = VK_NULL_HANDLE;
VkDescriptorPool g_pool = VK_NULL_HANDLE;
VkCommandPool g_upload_pool = VK_NULL_HANDLE;
VkSampler g_sampler = VK_NULL_HANDLE;
ImFont *g_regular_font = nullptr;
std::chrono::steady_clock::time_point g_last_frame{};
// Every picture the menus show takes one (fonts, the main menu's painting, save icons), as on Windows.
constexpr std::uint32_t kPoolSize = 1024u;

// A texture of the menus' own: kept until the program ends, like Windows' descriptors.
struct UploadedImage {
    VkImage image{VK_NULL_HANDLE};
    VkDeviceMemory memory{VK_NULL_HANDLE};
    VkImageView view{VK_NULL_HANDLE};
};
std::vector<UploadedImage> g_uploads;

void check_result(VkResult result) {
    if (result != VK_SUCCESS) std::cerr << "[imgui-vulkan] Vulkan error " << static_cast<int>(result) << "\n";
}

std::uint32_t memory_type(std::uint32_t allowed, VkMemoryPropertyFlags wanted) {
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(g_target.physical, &properties);
    for (std::uint32_t i = 0u; i < properties.memoryTypeCount; ++i) {
        if ((allowed & (1u << i)) != 0u && (properties.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
    }
    return UINT32_MAX;
}

ImGuiKey imgui_key(SDL_Keycode key) {
    if (key >= SDLK_a && key <= SDLK_z) return static_cast<ImGuiKey>(ImGuiKey_A + (key - SDLK_a));
    if (key >= SDLK_0 && key <= SDLK_9) return static_cast<ImGuiKey>(ImGuiKey_0 + (key - SDLK_0));
    if (key >= SDLK_F1 && key <= SDLK_F12) return static_cast<ImGuiKey>(ImGuiKey_F1 + (key - SDLK_F1));
    switch (key) {
    case SDLK_TAB: return ImGuiKey_Tab;
    case SDLK_LEFT: return ImGuiKey_LeftArrow;
    case SDLK_RIGHT: return ImGuiKey_RightArrow;
    case SDLK_UP: return ImGuiKey_UpArrow;
    case SDLK_DOWN: return ImGuiKey_DownArrow;
    case SDLK_PAGEUP: return ImGuiKey_PageUp;
    case SDLK_PAGEDOWN: return ImGuiKey_PageDown;
    case SDLK_HOME: return ImGuiKey_Home;
    case SDLK_END: return ImGuiKey_End;
    case SDLK_INSERT: return ImGuiKey_Insert;
    case SDLK_DELETE: return ImGuiKey_Delete;
    case SDLK_BACKSPACE: return ImGuiKey_Backspace;
    case SDLK_SPACE: return ImGuiKey_Space;
    case SDLK_RETURN: return ImGuiKey_Enter;
    case SDLK_KP_ENTER: return ImGuiKey_KeypadEnter;
    case SDLK_ESCAPE: return ImGuiKey_Escape;
    case SDLK_LCTRL: return ImGuiKey_LeftCtrl;
    case SDLK_RCTRL: return ImGuiKey_RightCtrl;
    case SDLK_LSHIFT: return ImGuiKey_LeftShift;
    case SDLK_RSHIFT: return ImGuiKey_RightShift;
    case SDLK_LALT: return ImGuiKey_LeftAlt;
    case SDLK_RALT: return ImGuiKey_RightAlt;
    default: return ImGuiKey_None;
    }
}

// A controller's button as Dear ImGui's, as its own SDL backend maps them: the options window steps through its tabs
// with LB / RB and closes with B, as on Windows.
ImGuiKey imgui_pad_button(Uint8 button) {
    switch (button) {
    case SDL_CONTROLLER_BUTTON_A: return ImGuiKey_GamepadFaceDown;
    case SDL_CONTROLLER_BUTTON_B: return ImGuiKey_GamepadFaceRight;
    case SDL_CONTROLLER_BUTTON_X: return ImGuiKey_GamepadFaceLeft;
    case SDL_CONTROLLER_BUTTON_Y: return ImGuiKey_GamepadFaceUp;
    case SDL_CONTROLLER_BUTTON_BACK: return ImGuiKey_GamepadBack;
    case SDL_CONTROLLER_BUTTON_START: return ImGuiKey_GamepadStart;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return ImGuiKey_GamepadL1;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return ImGuiKey_GamepadR1;
    case SDL_CONTROLLER_BUTTON_LEFTSTICK: return ImGuiKey_GamepadL3;
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return ImGuiKey_GamepadR3;
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return ImGuiKey_GamepadDpadUp;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return ImGuiKey_GamepadDpadDown;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return ImGuiKey_GamepadDpadLeft;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return ImGuiKey_GamepadDpadRight;
    default: return ImGuiKey_None;
    }
}

// A stick's or a trigger's position as Dear ImGui's analog keys, past a dead zone of a quarter (its SDL backend's).
void replay_pad_axis(const SDL_ControllerAxisEvent &axis) {
    ImGuiIO &io = ImGui::GetIO();
    constexpr float kDeadZone = 0.25f;
    const float value = std::clamp(static_cast<float>(axis.value) / 32767.0f, -1.0f, 1.0f);
    const auto amount = [](float v) { return std::clamp((v - kDeadZone) / (1.0f - kDeadZone), 0.0f, 1.0f); };
    const auto both_ways = [&](ImGuiKey negative, ImGuiKey positive) {
        const float back = amount(-value);
        const float ahead = amount(value);
        io.AddKeyAnalogEvent(negative, back > 0.1f, back);
        io.AddKeyAnalogEvent(positive, ahead > 0.1f, ahead);
    };
    switch (axis.axis) {
    case SDL_CONTROLLER_AXIS_LEFTX: both_ways(ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight); break;
    case SDL_CONTROLLER_AXIS_LEFTY: both_ways(ImGuiKey_GamepadLStickUp, ImGuiKey_GamepadLStickDown); break;
    case SDL_CONTROLLER_AXIS_RIGHTX: both_ways(ImGuiKey_GamepadRStickLeft, ImGuiKey_GamepadRStickRight); break;
    case SDL_CONTROLLER_AXIS_RIGHTY: both_ways(ImGuiKey_GamepadRStickUp, ImGuiKey_GamepadRStickDown); break;
    case SDL_CONTROLLER_AXIS_TRIGGERLEFT: io.AddKeyAnalogEvent(ImGuiKey_GamepadL2, amount(value) > 0.1f, amount(value)); break;
    case SDL_CONTROLLER_AXIS_TRIGGERRIGHT: io.AddKeyAnalogEvent(ImGuiKey_GamepadR2, amount(value) > 0.1f, amount(value)); break;
    default: break;
    }
}

// What SDL_PollEvent saw, as Dear ImGui's input. The mouse is in the window's units; the menus draw in the image's
// pixels, which differ on a scaled desktop.
void replay(const SDL_Event &event, float scale_x, float scale_y) {
    ImGuiIO &io = ImGui::GetIO();
    switch (event.type) {
    case SDL_MOUSEMOTION:
        io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
        io.AddMousePosEvent(static_cast<float>(event.motion.x) * scale_x, static_cast<float>(event.motion.y) * scale_y);
        break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP: {
        int button = -1;
        if (event.button.button == SDL_BUTTON_LEFT) button = 0;
        if (event.button.button == SDL_BUTTON_RIGHT) button = 1;
        if (event.button.button == SDL_BUTTON_MIDDLE) button = 2;
        if (event.button.button == SDL_BUTTON_X1) button = 3;
        if (event.button.button == SDL_BUTTON_X2) button = 4;
        if (button < 0) break;
        io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
        io.AddMousePosEvent(static_cast<float>(event.button.x) * scale_x, static_cast<float>(event.button.y) * scale_y);
        io.AddMouseButtonEvent(button, event.type == SDL_MOUSEBUTTONDOWN);
        break;
    }
    case SDL_MOUSEWHEEL: {
        // As Dear ImGui's own SDL backend: its horizontal wheel runs the other way round.
        float x = -event.wheel.preciseX;
        float y = event.wheel.preciseY;
        if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
            x = -x;
            y = -y;
        }
        io.AddMouseWheelEvent(x, y);
        break;
    }
    case SDL_KEYDOWN:
    case SDL_KEYUP: {
        const bool down = event.type == SDL_KEYDOWN;
        const Uint16 mod = event.key.keysym.mod;
        io.AddKeyEvent(ImGuiMod_Ctrl, (mod & KMOD_CTRL) != 0);
        io.AddKeyEvent(ImGuiMod_Shift, (mod & KMOD_SHIFT) != 0);
        io.AddKeyEvent(ImGuiMod_Alt, (mod & KMOD_ALT) != 0);
        io.AddKeyEvent(ImGuiMod_Super, (mod & KMOD_GUI) != 0);
        const ImGuiKey key = imgui_key(event.key.keysym.sym);
        if (key != ImGuiKey_None) io.AddKeyEvent(key, down);
        break;
    }
    case SDL_TEXTINPUT:
        io.AddInputCharactersUTF8(event.text.text);
        break;
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP: {
        const ImGuiKey key = imgui_pad_button(event.cbutton.button);
        if (key != ImGuiKey_None) io.AddKeyEvent(key, event.type == SDL_CONTROLLERBUTTONDOWN);
        break;
    }
    case SDL_CONTROLLERAXISMOTION:
        replay_pad_axis(event.caxis);
        break;
    case SDL_WINDOWEVENT:
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) io.AddFocusEvent(true);
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) io.AddFocusEvent(false);
        if (event.window.event == SDL_WINDOWEVENT_LEAVE) io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        break;
    default:
        break;
    }
}

bool initialize(const ImguiVulkanTarget &target) {
    g_target = target;
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kPoolSize};
    VkDescriptorPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pool.maxSets = kPoolSize;
    pool.poolSizeCount = 1u;
    pool.pPoolSizes = &size;
    if (vkCreateDescriptorPool(target.device, &pool, nullptr, &g_pool) != VK_SUCCESS) return false;
    VkCommandPoolCreateInfo commands{};
    commands.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    commands.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    commands.queueFamilyIndex = target.queue_family;
    if (vkCreateCommandPool(target.device, &commands, nullptr, &g_upload_pool) != VK_SUCCESS) return false;
    VkSamplerCreateInfo sampler{};
    sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler.magFilter = VK_FILTER_LINEAR;
    sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = 1.0f;
    if (vkCreateSampler(target.device, &sampler, nullptr, &g_sampler) != VK_SUCCESS) return false;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    // The window belongs to the game thread: the cursor is left to display_window_sdl.cpp.
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    io.BackendPlatformName = "lcs_sdl_events";
    // A controller's buttons and sticks come in as SDL events (replay), for the options window's navigation.
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    ImGui::StyleColorsDark();
    // The menu's font stays the default: this one is added after it.
    g_regular_font = io.Fonts->AddFontDefault();
    std::error_code font_error;
    for (const char *regular : {"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
                                "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
                                "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf",
                                "/usr/local/share/fonts/dejavu/DejaVuSans-Bold.ttf"}) {
        if (!std::filesystem::is_regular_file(regular, font_error)) continue;
        if (ImFont *loaded = io.Fonts->AddFontFromFileTTF(regular)) g_regular_font = loaded;
        break;
    }

    ImGui_ImplVulkan_InitInfo info{};
    // Vulkan is linked directly, so a lower version than the instance's is fine: it only picks optional functions.
    info.ApiVersion = VK_API_VERSION_1_0;
    info.Instance = target.instance;
    info.PhysicalDevice = target.physical;
    info.Device = target.device;
    info.QueueFamily = target.queue_family;
    info.Queue = target.queue;
    info.DescriptorPool = g_pool;
    info.MinImageCount = std::max(2u, target.image_count);
    info.ImageCount = std::max(2u, target.image_count);
    info.PipelineInfoMain.RenderPass = target.render_pass;
    info.PipelineInfoMain.Subpass = 0u;
    info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    info.CheckVkResultFn = check_result;
    if (!ImGui_ImplVulkan_Init(&info)) return false;
    g_render_pass = target.render_pass;
    settings_list_register();
    return true;
}

// LCS_TEST_MENU=1 opens the options window by itself (settings_test_menu_step).
bool test_menu_enabled() {
    static const bool enabled = [] {
        const char *text = std::getenv("LCS_TEST_MENU");
        return text != nullptr && *text == '1';
    }();
    return enabled;
}

// A menu that takes the window's input: the main menu, the save list, the options window, or the pause menu's row (the
// game still gets the keys there, for its own pages).
bool menu_takes_input() noexcept { return frontend_menu_active() || host_settings_open() || pause_menu_visible(); }

// The trainer's line of text (its coordinates), at the top of the screen, as on Windows.
void draw_trainer_overlay() {
    const std::string overlay = trainer_overlay_text();
    if (overlay.empty()) return;
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, 12.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.45f);
    ImGui::Begin("##trainer-overlay", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::TextUnformatted(overlay.c_str());
    ImGui::End();
}

}  // namespace

void imgui_menu_note_event(const SDL_Event &event) noexcept {
    // A click that closes the menu (a save slot, a main menu item) is released after it is gone. The release still goes
    // to Dear ImGui, which otherwise keeps the button down, and the next menu misses its first click.
    if (!menu_takes_input()) {
        if (event.type != SDL_MOUSEBUTTONUP || event.button.button >= 32u) return;
        std::lock_guard lock(g_queue_mutex);
        const std::uint32_t bit = 1u << event.button.button;
        if ((g_buttons_down & bit) == 0u) return;
        g_buttons_down &= ~bit;
        try {
            if (g_queue.size() < 4096u) g_queue.push_back(event);
        } catch (...) {
        }
        return;
    }
    switch (event.type) {
    case SDL_MOUSEMOTION:
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
    case SDL_MOUSEWHEEL:
    case SDL_KEYDOWN:
    case SDL_KEYUP:
    case SDL_TEXTINPUT:
    case SDL_WINDOWEVENT:
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP:
    case SDL_CONTROLLERAXISMOTION:
        break;
    default:
        return;
    }
    try {
        std::lock_guard lock(g_queue_mutex);
        if ((event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) && event.button.button < 32u) {
            const std::uint32_t bit = 1u << event.button.button;
            g_buttons_down = event.type == SDL_MOUSEBUTTONDOWN ? g_buttons_down | bit : g_buttons_down & ~bit;
        }
        // A menu that is not drawing cannot drain this.
        if (g_queue.size() < 4096u) g_queue.push_back(event);
    } catch (...) {
    }
}

void imgui_menu_note_window_size(int width, int height) noexcept {
    std::lock_guard lock(g_queue_mutex);
    g_window_width = width;
    g_window_height = height;
}

ImFont *imgui_menu_regular_font() noexcept { return g_regular_font; }

bool imgui_menu_wanted() noexcept {
    return menu_takes_input() || g_was_open || test_menu_enabled() || !trainer_overlay_text().empty();
}

bool imgui_menu_failed() noexcept { return g_failed.load(std::memory_order_relaxed); }

ImTextureID imgui_menu_upload_rgba(std::uint32_t width, std::uint32_t height, const std::vector<std::byte> &rgba) noexcept {
    const std::size_t bytes = static_cast<std::size_t>(width) * height * 4u;
    if (!g_initialized || width == 0u || height == 0u || rgba.size() < bytes) return ImTextureID{};
    const VkDevice device = g_target.device;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    UploadedImage uploaded;
    const auto cleanup = [&](bool keep_image) {
        if (fence != VK_NULL_HANDLE) vkDestroyFence(device, fence, nullptr);
        if (command != VK_NULL_HANDLE) vkFreeCommandBuffers(device, g_upload_pool, 1u, &command);
        if (staging != VK_NULL_HANDLE) vkDestroyBuffer(device, staging, nullptr);
        if (staging_memory != VK_NULL_HANDLE) vkFreeMemory(device, staging_memory, nullptr);
        if (keep_image) return;
        if (uploaded.view != VK_NULL_HANDLE) vkDestroyImageView(device, uploaded.view, nullptr);
        if (uploaded.image != VK_NULL_HANDLE) vkDestroyImage(device, uploaded.image, nullptr);
        if (uploaded.memory != VK_NULL_HANDLE) vkFreeMemory(device, uploaded.memory, nullptr);
    };
    const auto fail = [&] {
        cleanup(false);
        return ImTextureID{};
    };

    // The pixels, in memory the CPU writes.
    VkBufferCreateInfo buffer{};
    buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer.size = bytes;
    buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &buffer, nullptr, &staging) != VK_SUCCESS) return fail();
    VkMemoryRequirements needs{};
    vkGetBufferMemoryRequirements(device, staging, &needs);
    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = needs.size;
    allocate.memoryTypeIndex =
        memory_type(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (allocate.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device, &allocate, nullptr, &staging_memory) != VK_SUCCESS ||
        vkBindBufferMemory(device, staging, staging_memory, 0u) != VK_SUCCESS)
        return fail();
    void *mapped = nullptr;
    if (vkMapMemory(device, staging_memory, 0u, bytes, 0u, &mapped) != VK_SUCCESS) return fail();
    std::memcpy(mapped, rgba.data(), bytes);
    vkUnmapMemory(device, staging_memory);

    // The image the menus sample.
    VkImageCreateInfo image{};
    image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = VK_FORMAT_R8G8B8A8_UNORM;
    image.extent = {width, height, 1u};
    image.mipLevels = 1u;
    image.arrayLayers = 1u;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device, &image, nullptr, &uploaded.image) != VK_SUCCESS) return fail();
    vkGetImageMemoryRequirements(device, uploaded.image, &needs);
    allocate.allocationSize = needs.size;
    allocate.memoryTypeIndex = memory_type(needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (allocate.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(device, &allocate, nullptr, &uploaded.memory) != VK_SUCCESS ||
        vkBindImageMemory(device, uploaded.image, uploaded.memory, 0u) != VK_SUCCESS)
        return fail();
    VkImageViewCreateInfo view{};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = uploaded.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = VK_FORMAT_R8G8B8A8_UNORM;
    view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view.subresourceRange.levelCount = 1u;
    view.subresourceRange.layerCount = 1u;
    if (vkCreateImageView(device, &view, nullptr, &uploaded.view) != VK_SUCCESS) return fail();

    // The copy, in a command buffer of its own: the frame's own one is still being recorded.
    VkCommandBufferAllocateInfo allocate_command{};
    allocate_command.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate_command.commandPool = g_upload_pool;
    allocate_command.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate_command.commandBufferCount = 1u;
    if (vkAllocateCommandBuffers(device, &allocate_command, &command) != VK_SUCCESS) return fail();
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(command, &begin) != VK_SUCCESS) return fail();
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = uploaded.image;
    barrier.subresourceRange = view.subresourceRange;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr, 0u,
                         nullptr, 1u, &barrier);
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1u;
    region.imageExtent = {width, height, 1u};
    vkCmdCopyBufferToImage(command, staging, uploaded.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0u, 0u, nullptr, 0u,
                         nullptr, 1u, &barrier);
    if (vkEndCommandBuffer(command) != VK_SUCCESS) return fail();
    VkFenceCreateInfo fence_info{};
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(device, &fence_info, nullptr, &fence) != VK_SUCCESS) return fail();
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &command;
    if (vkQueueSubmit(g_target.queue, 1u, &submit, fence) != VK_SUCCESS ||
        vkWaitForFences(device, 1u, &fence, VK_TRUE, ~std::uint64_t{0}) != VK_SUCCESS)
        return fail();

    const VkDescriptorSet set = ImGui_ImplVulkan_AddTexture(g_sampler, uploaded.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (set == VK_NULL_HANDLE) return fail();
    cleanup(true);
    try {
        g_uploads.push_back(uploaded);
    } catch (...) {
    }
    // Dear ImGui's Vulkan backend takes the descriptor set as the texture's identifier.
    ImTextureID id{};
    static_assert(sizeof(set) <= sizeof(id));
    std::memcpy(&id, &set, sizeof(set));
    return id;
}

void imgui_menu_record(const ImguiVulkanTarget &target, VkCommandBuffer command) noexcept {
    if (g_failed || target.width == 0u || target.height == 0u) return;
    try {
        if (!g_initialized) {
            if (!initialize(target)) {
                std::cerr << "[imgui-vulkan] the menus can't be drawn: Dear ImGui's Vulkan setup failed\n";
                g_failed = true;
                return;
            }
            g_initialized = true;
        }
        g_target = target;
        // A new window format means a new pass: the pipeline is made for the pass, the textures stay.
        if (target.render_pass != g_render_pass) {
            ImGui_ImplVulkan_PipelineInfo pipeline{};
            pipeline.RenderPass = target.render_pass;
            pipeline.Subpass = 0u;
            pipeline.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
            ImGui_ImplVulkan_CreateMainPipeline(&pipeline);
            g_render_pass = target.render_pass;
        }

        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = ImVec2(static_cast<float>(target.width), static_cast<float>(target.height));
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        const auto now = std::chrono::steady_clock::now();
        const float elapsed = g_last_frame.time_since_epoch().count() == 0
                                  ? 1.0f / 60.0f
                                  : std::chrono::duration<float>(now - g_last_frame).count();
        io.DeltaTime = std::clamp(elapsed, 0.0001f, 0.25f);
        g_last_frame = now;

        std::vector<SDL_Event> events;
        float scale_x = 1.0f;
        float scale_y = 1.0f;
        {
            std::lock_guard lock(g_queue_mutex);
            events.swap(g_queue);
            if (g_window_width > 0) scale_x = static_cast<float>(target.width) / static_cast<float>(g_window_width);
            if (g_window_height > 0) scale_y = static_cast<float>(target.height) / static_cast<float>(g_window_height);
        }
        for (const SDL_Event &event : events) replay(event, scale_x, scale_y);

        ImGui_ImplVulkan_NewFrame();
        ImGui::NewFrame();
        // The options window (F10), as on Windows: over the main menu, and closed by its own Esc, B or close box.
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
        g_was_open = open_now;
        if (open_now && !opts::draw_menu()) {
            host_settings_handle(HostSettingsKey::Close);
            opts::close_menu();
            g_was_open = false;
        }
        draw_trainer_overlay();
        ImGui::Render();
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), command);
    } catch (const std::exception &error) {
        std::cerr << "[imgui-vulkan] " << error.what() << "\n";
    } catch (...) {
    }
}

}  // namespace lcs

#endif
