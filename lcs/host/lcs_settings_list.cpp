// Every option of the F10 menu and of the main menu's Options, with the Controls tab's key capture. See
// lcs_settings_list.hpp.

#include "lcs_settings_list.hpp"

#include "display_window.hpp"
#include "lcs_display_menu.hpp"
#include "lcs_frontend_menu.hpp"
#include "lcs_frontend_music.hpp"
#include "lcs_frontend_options.hpp"
#include "lcs_key_bindings.hpp"
#include "lcs_menu.hpp"
#include "lcs_pause_menu.hpp"
#include "lcs_render_config.hpp"
#include "lcs_settings.hpp"
#include "lcs_settings_menu.hpp"
#include "lcs_texture_pack.hpp"
#include "lcs_trainer.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace lcs {
namespace {

using opts::Entry;
using opts::Kind;
using opts::Setting;
using opts::When;

const LcsConfiguration &config() { return lcs_render_configuration(); }

std::function<void(int)> persist_int(const char *section, const char *key) {
    return [section, key](int v) { host_settings_write(section, key, std::to_string(v)); };
}

std::function<void(int)> persist_bool(const char *section, const char *key) {
    return [section, key](int v) { host_settings_write(section, key, v != 0 ? "true" : "false"); };
}

// A float kept in the menu as a percentage or hundredths.
std::function<void(int)> persist_hundredths(const char *section, const char *key) {
    return [section, key](int v) { host_settings_write(section, key, std::to_string(static_cast<float>(v) / 100.0f)); };
}

// Rebinding a key: its button waits for the next key or mouse button, read from the system so that any can be used
// (display_window_key_held: Win32's virtual keys on Windows, SDL's keyboard and mouse elsewhere). F10 and F11 are the
// window's own.
constexpr const char *kCapturableKeys[] = {
    "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W",
    "X", "Y", "Z", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F12",
    "Space", "Enter", "Tab", "Backspace", "LeftShift", "RightShift", "LeftCtrl", "RightCtrl", "LeftAlt", "RightAlt",
    "Up", "Down", "Left", "Right",
    "Numpad0", "Numpad1", "Numpad2", "Numpad3", "Numpad4", "Numpad5", "Numpad6", "Numpad7", "Numpad8", "Numpad9",
    "NumpadPlus", "NumpadMinus", "Delete", "Insert", "Home", "End", "PageUp", "PageDown",
    "Comma", "Period", "Minus", "Equals",
    "MouseLeft", "MouseRight", "MouseMiddle", "Mouse4", "Mouse5",
};

HostKey capturable_key(const char *name) {
    HostKey key{}, extra{};
    return lookup_host_key(normalize_binding_token(name), key, extra) ? key : HostKey{};
}
int g_capturing_action = -1;
bool g_capture_waits_for_release = false;

std::string host_key_label(HostKey wanted) {
    if (wanted == HostKey::Escape) return "Escape";
    if (wanted == HostKey::WheelUp) return "WheelUp";
    if (wanted == HostKey::WheelDown) return "WheelDown";
    for (const char *name : kCapturableKeys) {
        if (capturable_key(name) == wanted) return name;
    }
    return "?";
}

std::string binding_label(BindAction action) {
    if (g_capturing_action == static_cast<int>(action)) return "Press a key or mouse button... (Esc cancels)";
    const ControlBindings &bindings = config().controls.bindings;
    const std::size_t index = bind_index(action);
    std::string text;
    for (std::uint8_t i = 0u; i < bindings.count[index]; ++i) {
        if (!text.empty()) text += ", ";
        text += host_key_label(bindings.keys[index][i]);
    }
    return text.empty() ? std::string("None") : text;
}

void set_binding(BindAction action, const char *token) {
    const char *name = bind_action_name(action);
    lcs_update_configuration([&](LcsConfiguration &c) {
        std::string warning;
        (void)apply_control_binding(c.controls.bindings, name, token, warning);
    });
    host_settings_write("controls", name, token);
}

void poll_key_capture() {
    if (g_capturing_action < 0) return;
    const auto down = [](const char *name) { return display_window_key_held(capturable_key(name)); };
    const auto action = static_cast<BindAction>(g_capturing_action);
    // The click on the button is still held when this starts.
    bool any = false;
    for (const char *name : kCapturableKeys) any = any || down(name);
    if (g_capture_waits_for_release) {
        g_capture_waits_for_release = any;
        return;
    }
    if (display_window_key_held(HostKey::Escape)) {
        g_capturing_action = -1;
        return;
    }
    const float wheel = ImGui::GetIO().MouseWheel;
    if (wheel != 0.0f) {
        set_binding(action, wheel > 0.0f ? "WheelUp" : "WheelDown");
        g_capturing_action = -1;
        return;
    }
    for (const char *name : kCapturableKeys) {
        if (!down(name)) continue;
        set_binding(action, name);
        g_capturing_action = -1;
        return;
    }
}

void register_options() {
    Setting s;
    // ---- Display
    s = {};
    s.id = "display.mode"; s.tab = "Display"; s.group = "Window"; s.title = "Window size";
    s.about = "The size of the game's window. Desktop follows your monitor."; s.kind = Kind::List; s.fallback = 2;
    s.entries = {{"Desktop", 0}, {"960x544", 2}, {"1440x816", 3}, {"1920x1088", 4}, {"2880x1632", 6}, {"3840x2176", 8}};
    s.when = When::NextLaunch;
    s.get_value = [] {
        const auto &d = config().display;
        return d.resolution_mode == DisplayResolutionMode::Desktop ? 0
             : d.resolution_mode == DisplayResolutionMode::Scale ? static_cast<int>(d.scale) : -1;
    };
    s.store = [](int v) {
        host_settings_write("display", "ResolutionMode", v == 0 ? "Desktop" : "Scale");
        if (v != 0) host_settings_write("display", "Scale", std::to_string(v));
    };
    opts::declare(s);

    s = {};
    s.id = "display.Fullscreen"; s.tab = "Display"; s.group = "Window"; s.title = "Fullscreen";
    s.about = "Borderless fullscreen. F11 also toggles it."; s.kind = Kind::Switch;
    s.get_value = [] { return config().display.fullscreen ? 1 : 0; };
    s.store = persist_bool("display", "Fullscreen");
    s.take = [](int v) {
        lcs_set_fullscreen_setting(v != 0);
        display_window_request_fullscreen(v != 0);
    };
    opts::declare(s);

    s = {};
    s.id = "display.VSync"; s.tab = "Display"; s.group = "Window"; s.title = "VSync";
    s.about = "Waits for the monitor's refresh. Prevents tearing."; s.kind = Kind::Switch; s.fallback = 1;
    s.get_value = [] { return config().display.vsync ? 1 : 0; };
    s.store = persist_bool("display", "VSync");
    s.take = [](int v) { lcs_update_configuration([v](LcsConfiguration &c) { c.display.vsync = v != 0; }); };
    opts::declare(s);

    s = {};
    s.id = "display.ShowFPS"; s.tab = "Display"; s.group = "Window"; s.title = "FPS counter";
    s.about = "Shows the frame rate in a corner of the screen."; s.kind = Kind::Switch;
    s.get_value = [] { return config().display.show_fps ? 1 : 0; };
    s.store = persist_bool("display", "ShowFPS");
    s.take = [](int v) { lcs_set_show_fps(v != 0); };
    opts::declare(s);

    s = {};
    s.id = "widescreen.Enabled"; s.tab = "Display"; s.group = "Picture"; s.title = "Widescreen";
    s.about = "Widens the view to the window's shape instead of the PSP's."; s.kind = Kind::Switch; s.fallback = 1;
    s.when = When::NextLaunch;
    s.get_value = [] { return config().widescreen.enabled ? 1 : 0; };
    s.store = persist_bool("widescreen", "Enabled");
    opts::declare(s);

    s = {};
    s.id = "display.MainMenu"; s.tab = "Display"; s.group = "Main menu"; s.title = "Show the main menu";
    s.about = "At launch. Off goes straight into your save, or a new game, after the logos and the title movie.";
    s.kind = Kind::Switch; s.fallback = 1;
    s.get_value = [] { return config().display.skip_main_menu ? 0 : 1; };
    s.store = [](int v) { host_settings_write("display", "SkipMainMenu", v != 0 ? "false" : "true"); };
    s.take = [](int v) { lcs_update_configuration([v](LcsConfiguration &c) { c.display.skip_main_menu = v == 0; }); };
    s.when = When::NextLaunch;
    opts::declare(s);

#if defined(_WIN32)
    {
        static const std::array<const char *, 4> tracks = {"intro", "finale", "ending", "off"};
        Setting m;
        m.id = "display.MenuMusic"; m.tab = "Display"; m.group = "Main menu"; m.title = "Music";
        m.about = "From your game's files. Follows the master volume.";
        m.kind = Kind::List; m.fallback = 0;
        m.entries = {{"Opening theme", 0}, {"Finale", 1}, {"Ending", 2}, {"Off", 3}};
        m.get_value = [] {
            const std::string &wanted = config().display.menu_music;
            for (std::size_t i = 0u; i < tracks.size(); ++i) {
                if (wanted == tracks[i]) return static_cast<int>(i);
            }
            return 0;
        };
        const auto stored = [](int v) { return std::string(tracks[static_cast<std::size_t>(std::clamp(v, 0, 3))]); };
        m.store = [stored](int v) { host_settings_write("display", "MenuMusic", stored(v)); };
        m.take = [stored](int v) {
            lcs_update_configuration([&](LcsConfiguration &c) { c.display.menu_music = stored(v); });
            frontend_music_select(stored(v));
        };
        opts::declare(m);
    }
#endif
    {
        Setting a;
        a.id = "display.MenuArt"; a.tab = "Display"; a.group = "Main menu"; a.title = "Painting";
        a.about = "Your own images, from the game folder's MENUART, then the game's. Random uses yours if you have any, among those that suit the window's shape.";
        a.kind = Kind::List; a.fallback = 0;
        a.entries_now = [] {
            std::vector<Entry> list{{"Random each start", 0}};
            int index = 0;
            for (const FrontendArtChoice &choice : frontend_art_choices()) list.push_back({choice.label, ++index});
            return list;
        };
        a.get_value = [] {
            const std::string &wanted = config().display.menu_art;
            const auto &choices = frontend_art_choices();
            for (std::size_t i = 0u; i < choices.size(); ++i) {
                if (wanted == choices[i].value) return static_cast<int>(i) + 1;
            }
            return 0;
        };
        const auto stored = [](int v) {
            const auto &choices = frontend_art_choices();
            return v > 0 && v <= static_cast<int>(choices.size()) ? choices[static_cast<std::size_t>(v - 1)].value : std::string("random");
        };
        a.store = [stored](int v) { host_settings_write("display", "MenuArt", stored(v)); };
        a.take = [stored](int v) { lcs_update_configuration([&](LcsConfiguration &c) { c.display.menu_art = stored(v); }); };
        a.when = When::NextLaunch;
        opts::declare(a);

        Setting q;
        q.id = "display.MenuArtQuality"; q.tab = "Display"; q.group = "Main menu"; q.title = "Painting quality";
        q.about = "For the game's own paintings. Automatic uses your texture pack's version when it has one, and otherwise the game's own, smoothly enlarged. Smooth always uses the game's own.";
        q.kind = Kind::List; q.fallback = 0;
        q.entries = {{"Automatic", 0}, {"Smooth", 2}};
        q.get_value = [] { return config().display.menu_art_quality == "smooth" ? 2 : 0; };
        const auto quality = [](int v) { return std::string(v == 2 ? "smooth" : "auto"); };
        q.store = [quality](int v) { host_settings_write("display", "MenuArtQuality", quality(v)); };
        q.take = [quality](int v) { lcs_update_configuration([&](LcsConfiguration &c) { c.display.menu_art_quality = quality(v); }); };
        q.when = When::NextLaunch;
        opts::declare(q);
    }

    s = {};
    s.id = "display.HudAtEdges"; s.tab = "Display"; s.group = "Picture"; s.title = "HUD at screen edges";
    s.about = "On a wide screen the HUD normally stays in the middle 16:9. This moves it out to the sides.";
    s.kind = Kind::Switch; s.fallback = 0;
    s.get_value = [] { return config().display.hud_at_edges ? 1 : 0; };
    s.store = persist_bool("display", "HudAtEdges");
    s.take = [](int v) { lcs_update_configuration([v](LcsConfiguration &c) { c.display.hud_at_edges = v != 0; }); };
    opts::declare(s);

    s = {};
    s.id = "display.HudScale"; s.tab = "Display"; s.group = "Picture"; s.title = "HUD size";
    s.about = "The size of the radar, weapon, health and money."; s.kind = Kind::Number; s.lo = 25; s.hi = 100;
    s.fallback = 75; s.shown_as = "%d%%"; s.when = When::NextLaunch;
    s.get_value = [] { return static_cast<int>(std::lround(config().display.hud_scale * 100.0f)); };
    s.store = persist_hundredths("display", "HudScale");
    opts::declare(s);

    s = {};
    s.id = "display.ButtonPrompts"; s.tab = "Display"; s.group = "Picture"; s.title = "Button icons";
    s.about = "Xbox and keyboard icons need the packs the launcher builds from your disc."; s.kind = Kind::List;
    s.entries = {{"PlayStation", 0}, {"Xbox", 1}, {"Keyboard and mouse", 2}}; s.when = When::NextLaunch;
    s.get_value = [] {
        const std::string &style = config().display.prompt_style;
        return style == "xbox" ? 1 : style == "kb" ? 2 : 0;
    };
    s.store = [](int v) { host_settings_write("display", "ButtonPrompts", v == 1 ? "xbox" : v == 2 ? "kb" : "Original"); };
    opts::declare(s);

    // ---- Graphics
    s = {};
    s.id = "rendering.resolution"; s.tab = "Graphics"; s.group = "Quality"; s.title = "Internal resolution";
    s.about = "What the game renders at. Higher is sharper and heavier. Desktop matches your monitor.";
    s.kind = Kind::List; s.fallback = 3; s.when = When::NextLaunch;
    s.entries = {{"Desktop", 0},    {"480x272", 1},   {"960x544", 2},   {"1440x816", 3}, {"1920x1088", 4},
                 {"2400x1360", 5}, {"2880x1632", 6}, {"3360x1904", 7}, {"3840x2176", 8}};
    s.get_value = [] {
        const auto &r = config().rendering;
        return r.internal_resolution_mode == InternalResolutionMode::Desktop ? 0
             : r.internal_resolution_mode == InternalResolutionMode::Scale ? static_cast<int>(r.internal_scale) : -1;
    };
    s.store = [](int v) {
        host_settings_write("rendering", "InternalResolutionMode", v == 0 ? "Desktop" : "Scale");
        if (v != 0) host_settings_write("rendering", "InternalScale", std::to_string(v));
    };
    opts::declare(s);

#if defined(_WIN32)
    s = {};
    s.id = "rendering.MSAA"; s.tab = "Graphics"; s.group = "Quality"; s.title = "Anti-aliasing (MSAA)";
    s.about = "Smooths jagged edges. Higher is heavier on the GPU."; s.kind = Kind::List; s.fallback = 1;
    s.entries = {{"Off", 1}, {"2x", 2}, {"4x", 4}, {"8x", 8}}; s.when = When::NextLaunch;
    s.get_value = [] { return static_cast<int>(config().rendering.msaa); };
    s.store = persist_int("rendering", "MSAA");
    opts::declare(s);
#endif

    s = {};
    s.id = "rendering.AnisotropicFiltering"; s.tab = "Graphics"; s.group = "Quality"; s.title = "Anisotropic filtering";
    s.about = "Keeps textures sharp at shallow angles, such as roads."; s.kind = Kind::List; s.fallback = 1;
    s.entries = {{"Off", 1}, {"2x", 2}, {"4x", 4}, {"8x", 8}, {"16x", 16}}; s.when = When::NextLaunch;
    s.get_value = [] { return static_cast<int>(config().rendering.anisotropic_filtering); };
    s.store = persist_int("rendering", "AnisotropicFiltering");
    opts::declare(s);

    s = {};
    s.id = "rendering.TextureLodBias"; s.tab = "Graphics"; s.group = "Quality"; s.title = "Texture sharpness";
    s.about = "Negative keeps distant textures sharper, but they can shimmer."; s.kind = Kind::Number; s.lo = -8; s.hi = 8;
    s.when = When::NextLaunch;
    s.get_value = [] { return static_cast<int>(std::lround(config().rendering.texture_lod_bias)); };
    s.store = persist_int("rendering", "TextureLodBias");
    opts::declare(s);

    s = {};
    s.id = "rendering.ViewDistance"; s.tab = "Graphics"; s.group = "World"; s.title = "View distance";
    s.about = "How far the world draws. 1 is the original, and 2 and up also use detailed scenery from nearby sectors.";
    s.kind = Kind::List; s.fallback = 100;
    s.entries = {{"1 (original)", 100}, {"1.25", 125}, {"1.5", 150}, {"1.75", 175}, {"2", 200}, {"2.5", 250}, {"3", 300}, {"4", 400}};
    s.get_value = [] { return static_cast<int>(std::lround(view_distance_scale() * 100.0f)); };
    s.store = persist_hundredths("rendering", "ViewDistance");
    s.take = [](int v) { lcs_set_view_distance(static_cast<float>(v) / 100.0f); };
    opts::declare(s);

    s = {};
    s.id = "rendering.TexturePack"; s.tab = "Graphics"; s.group = "Textures"; s.title = "Texture pack";
    s.about = "PPSSPP texture packs from the game's TEXTURES folder. Applies at once.";
    s.kind = Kind::List; s.fallback = 0;
    s.entries_now = [] {
        std::vector<Entry> list{{"Original", 0}};
        int index = 0;
        for (const std::string &name : texture_pack_names()) list.push_back({name, ++index});
        return list;
    };
    s.get_value = [] { return texture_pack_current_index(); };
    s.store = [](int v) {
        const auto &names = texture_pack_names();
        host_settings_write("rendering", "TexturePack",
                            v > 0 && v <= static_cast<int>(names.size()) ? names[static_cast<std::size_t>(v - 1)] : std::string("Original"));
    };
    s.take = [](int v) { texture_pack_select(v); };
    opts::declare(s);

    s = {};
    s.id = "rendering.SecondTexturePack"; s.tab = "Graphics"; s.group = "Textures"; s.title = "Second texture pack";
    s.about = "Under the first: it fills in what the first doesn't replace. Applies at once.";
    s.kind = Kind::List; s.fallback = 0;
    s.entries_now = [] {
        std::vector<Entry> list{{"None", 0}};
        int index = 0;
        for (const std::string &name : texture_pack_names()) list.push_back({name, ++index});
        return list;
    };
    s.get_value = [] { return texture_pack_second_index(); };
    s.store = [](int v) {
        const auto &names = texture_pack_names();
        host_settings_write("rendering", "SecondTexturePack",
                            v > 0 && v <= static_cast<int>(names.size()) ? names[static_cast<std::size_t>(v - 1)] : std::string("None"));
    };
    s.take = [](int v) { texture_pack_select_second(v); };
    opts::declare(s);

    const auto lights_off = [] { return !config().rendering.lod_lights; };
    s = {};
    s.id = "rendering.LodLights"; s.tab = "Graphics"; s.group = "Distant lights"; s.title = "Distant street lights";
    s.about = "Street lights and traffic signals visible from far away, from Project2DFX by ThirteenAG.";
    s.kind = Kind::Switch; s.fallback = 1;
    s.get_value = [] { return config().rendering.lod_lights ? 1 : 0; };
    s.store = persist_bool("rendering", "LodLights");
    s.take = [](int v) { lcs_update_configuration([v](LcsConfiguration &c) { c.rendering.lod_lights = v != 0; }); };
    opts::declare(s);

    s = {};
    s.id = "rendering.LodLightsRange"; s.tab = "Graphics"; s.group = "Distant lights"; s.title = "Range";
    s.about = "How far away the lights show."; s.kind = Kind::List; s.fallback = 500;
    s.entries = {{"250", 250}, {"500", 500}, {"750", 750}, {"1000", 1000}, {"1500", 1500}, {"2000", 2000}};
    s.get_value = [] { return static_cast<int>(config().rendering.lod_lights_range); };
    s.store = persist_int("rendering", "LodLightsRange");
    s.take = [](int v) {
        lcs_update_configuration([v](LcsConfiguration &c) { c.rendering.lod_lights_range = static_cast<float>(v); });
    };
    s.held = lights_off; s.held_note = "Turn the distant lights on to change this.";
    opts::declare(s);

    s = {};
    s.id = "rendering.LodLightsRadius"; s.tab = "Graphics"; s.group = "Distant lights"; s.title = "Size";
    s.about = "How big the lights are."; s.kind = Kind::Number; s.lo = 50; s.hi = 300; s.fallback = 100;
    s.shown_as = "%d%%";
    s.get_value = [] { return static_cast<int>(std::lround(config().rendering.lod_lights_radius * 100.0f)); };
    s.store = persist_hundredths("rendering", "LodLightsRadius");
    s.take = [](int v) {
        lcs_update_configuration([v](LcsConfiguration &c) { c.rendering.lod_lights_radius = static_cast<float>(v) / 100.0f; });
    };
    s.held = lights_off; s.held_note = "Turn the distant lights on to change this.";
    opts::declare(s);

    // ---- Controls
    s = {};
    s.id = "controls.MouseSensitivity"; s.tab = "Controls"; s.group = "Camera"; s.title = "Mouse sensitivity";
    s.about = "How fast the mouse turns the camera."; s.kind = Kind::Number; s.lo = 1; s.hi = 100; s.fallback = 12;
    s.get_value = [] { return static_cast<int>(config().controls.mouse_sensitivity); };
    s.store = persist_int("controls", "MouseSensitivity");
    s.take = [](int v) {
        lcs_update_configuration([v](LcsConfiguration &c) { c.controls.mouse_sensitivity = static_cast<std::uint32_t>(v); });
    };
    opts::declare(s);

    s = {};
    s.id = "controls.CameraSmoothing"; s.tab = "Controls"; s.group = "Camera"; s.title = "Camera smoothing";
    s.about = "Softens camera motion. 0 follows the input directly."; s.kind = Kind::Number; s.lo = 0; s.hi = 100;
    s.fallback = 50;
    s.get_value = [] { return static_cast<int>(config().controls.camera_smoothing); };
    s.store = persist_int("controls", "CameraSmoothing");
    s.take = [](int v) {
        lcs_update_configuration([v](LcsConfiguration &c) { c.controls.camera_smoothing = static_cast<std::uint32_t>(v); });
    };
    opts::declare(s);

    s = {};
    s.id = "controls.InvertCameraY"; s.tab = "Controls"; s.group = "Camera"; s.title = "Invert vertical camera";
    s.about = "Moving up looks down."; s.kind = Kind::Switch;
    s.get_value = [] { return config().controls.invert_camera_y ? 1 : 0; };
    s.store = persist_bool("controls", "InvertCameraY");
    s.take = [](int v) { lcs_update_configuration([v](LcsConfiguration &c) { c.controls.invert_camera_y = v != 0; }); };
    opts::declare(s);

    s = {};
    s.id = "controls.AutoAim"; s.tab = "Controls"; s.group = "Aiming"; s.title = "Auto-aim";
    s.about = "Locks on to targets. Off aims freely with the camera.";
    s.kind = Kind::Switch; s.fallback = 1;
    s.get_value = [] { return config().controls.auto_aim ? 1 : 0; };
    s.store = persist_bool("controls", "AutoAim");
    s.take = [](int v) { lcs_update_configuration([v](LcsConfiguration &c) { c.controls.auto_aim = v != 0; }); };
    opts::declare(s);

    for (int i = 0; i < static_cast<int>(BindAction::Count); ++i) {
        const auto action = static_cast<BindAction>(i);
        Setting a;
        a.id = std::string("controls.key.") + bind_action_name(action);
        a.tab = "Controls"; a.group = "Keyboard and mouse"; a.title = bind_action_name(action);
        a.about = "Click, then press the key or mouse button to use instead. Several keys for one action: edit LCSNative.ini.";
        a.kind = Kind::Button;
        a.button_text_now = [action] { return binding_label(action); };
        a.take = [i](int) {
            g_capturing_action = i;
            g_capture_waits_for_release = true;
        };
        opts::declare(a);
    }

    // ---- Game
    s = {};
    s.id = "timing.FrameRate"; s.tab = "Game"; s.group = "Timing"; s.title = "Frame rate";
    s.about = "30 is the PSP's rate and 60 is the tested one. Above 60 is experimental: physics and missions are not "
             "fully tested there. With VSync on, don't go above your monitor's refresh rate.";
    s.kind = Kind::List; s.fallback = 60;
    s.entries = {{"30", 30}, {"60", 60}, {"74 (experimental)", 74}, {"75 (experimental)", 75},
                 {"90 (experimental)", 90}, {"100 (experimental)", 100}};
    s.get_value = [] { return static_cast<int>(config().timing.frame_rate); };
    s.store = persist_int("timing", "FrameRate");
    s.take = [](int v) { lcs_set_frame_rate(static_cast<std::uint32_t>(v)); };
    opts::declare(s);

    s = {};
    s.id = "display.ClassicPause"; s.tab = "Game"; s.group = "Pause menu"; s.title = "Use the classic pause menu";
    s.about = "The game's own pause menu, instead of this one.";
    s.kind = Kind::Switch; s.fallback = 0;
    s.get_value = [] { return config().display.classic_pause ? 1 : 0; };
    s.store = [](int v) { host_settings_write("display", "ClassicPause", v != 0 ? "true" : "false"); };
    s.take = [](int v) { lcs_update_configuration([v](LcsConfiguration &c) { c.display.classic_pause = v != 0; }); };
    opts::declare(s);
    {
        const auto game_page = [](const char *key, const char *label, const char *help, int tab) {
            Setting a;
            a.id = key; a.tab = "Game"; a.group = "The game's own pages"; a.title = label; a.about = help;
            a.kind = Kind::Button; a.button_text = "Open";
            a.held = [] { return !lcs_menu_active(); };
            a.held_note = "Only from the pause menu.";
            a.take = [tab](int) { pause_menu_open_game_tab(tab); frontend_options_close(); };
            opts::declare(a);
        };
        game_page("gamepage.Display", "Game display settings", "Brightness, subtitles, radar and HUD modes.", 7);
        game_page("gamepage.Controls", "Game controls", "The game's control layouts, for a controller.", 5);
        game_page("gamepage.Language", "Language", "The game's language.", 9);
    }

#if defined(_WIN32)
    s = {};
    s.id = "display.RadioWheelSlowMotion"; s.tab = "Game"; s.group = "Radio"; s.title = "Slow motion in the radio and weapon wheels";
    s.about = "Slows the game while a wheel is open: hold Q in a vehicle for the radio, Tab on foot for weapons, or the right stick's button.";
    s.kind = Kind::Switch; s.fallback = 1;
    s.get_value = [] { return config().display.radio_wheel_slow_motion ? 1 : 0; };
    s.store = [](int v) { host_settings_write("display", "RadioWheelSlowMotion", v != 0 ? "true" : "false"); };
    s.take = [](int v) { lcs_update_configuration([v](LcsConfiguration &c) { c.display.radio_wheel_slow_motion = v != 0; }); };
    opts::declare(s);
#endif

    s = {};
    s.id = "display.Gps"; s.tab = "Game"; s.group = "GPS"; s.title = "GPS line on the radar";
    s.about = "In a vehicle, a line along the roads to your marker or the mission's objective.";
    s.kind = Kind::Switch; s.fallback = 1;
    s.get_value = [] { return config().display.gps ? 1 : 0; };
    s.store = [](int v) { host_settings_write("display", "Gps", v != 0 ? "true" : "false"); };
    s.take = [](int v) { lcs_update_configuration([v](LcsConfiguration &c) { c.display.gps = v != 0; }); };
    opts::declare(s);

    s = {};
    s.id = "display.AutoStateMinutes"; s.tab = "Game"; s.group = "Save states"; s.title = "Automatic state";
    s.about = "Saves a state every few minutes into Auto 1-3, replacing the oldest. The pause menu's States page loads them.";
    s.kind = Kind::List; s.fallback = 0;
    s.entries = {{"Off", 0}, {"Every 2 minutes", 2}, {"Every 5 minutes", 5}, {"Every 10 minutes", 10}, {"Every 15 minutes", 15}};
    s.get_value = [] { return static_cast<int>(config().display.auto_state_minutes); };
    s.store = [](int v) { host_settings_write("display", "AutoStateMinutes", std::to_string(v)); };
    s.take = [](int v) { lcs_update_configuration([v](LcsConfiguration &c) { c.display.auto_state_minutes = static_cast<std::uint32_t>(v); }); };
    opts::declare(s);

    s = {};
    s.id = "display.GpsWidth"; s.tab = "Game"; s.group = "GPS"; s.title = "GPS line width";
    s.about = "How thick the line is."; s.kind = Kind::Number; s.lo = 1; s.hi = 6; s.fallback = 2;
    s.get_value = [] { return static_cast<int>(config().display.gps_width); };
    s.store = [](int v) { host_settings_write("display", "GpsWidth", std::to_string(v)); };
    s.take = [](int v) { lcs_update_configuration([v](LcsConfiguration &c) { c.display.gps_width = static_cast<std::uint32_t>(v); }); };
    opts::declare(s);

    s = {};
    s.id = "audio.Volume"; s.tab = "Game"; s.group = "Sound"; s.title = "Master volume";
    s.about = "All game audio. Above 100 boosts it and can distort."; s.kind = Kind::Number; s.lo = 0; s.hi = 200;
    s.fallback = 100; s.shown_as = "%d%%"; s.when = When::NextLaunch;
    s.get_value = [] { return static_cast<int>(config().audio.volume); };
    s.store = persist_int("audio", "Volume");
    opts::declare(s);

    // ---- Trainer: the game's own cheats and a few helpers. Nothing here is saved: every start is the original game.
    const auto action = [](const char *key, const char *page, const char *section, const char *label, const char *button,
                           const char *help, TrainerAction what) {
        Setting a;
        a.id = key; a.tab = page; a.group = section; a.title = label; a.button_text = button; a.about = help;
        a.kind = Kind::Button;
        a.take = [what](int) { trainer_request(what); };
        opts::declare(a);
    };
    const auto hold = [](const char *key, const char *page, const char *section, const char *label, const char *help,
                         TrainerToggle what) {
        Setting a;
        a.id = key; a.tab = page; a.group = section; a.title = label; a.about = help; a.kind = Kind::Switch;
        a.get_value = [what] { return trainer_toggle(what) ? 1 : 0; };
        a.take = [what](int v) { trainer_set_toggle(what, v != 0); };
        opts::declare(a);
    };
    const auto button = [](const char *key, const char *page, const char *section, const char *label, const char *text,
                           const char *help, std::function<void(int)> run) {
        Setting a;
        a.id = key; a.tab = page; a.group = section; a.title = label; a.button_text = text; a.about = help;
        a.kind = Kind::Button;
        a.take = std::move(run);
        opts::declare(a);
    };

    hold("trainer.god", "Player", "Health", "God mode", "Keeps health and armor very high. It doesn't stop every instant death: you still die with a vehicle that blows up around you.", TrainerToggle::GodMode);
    action("trainer.health", "Player", "Health", "Health", "Fill", "The game's health cheat.", TrainerAction::Health);
    action("trainer.armor", "Player", "Health", "Armor", "Fill", "The game's armor cheat.", TrainerAction::Armor);
    action("trainer.money", "Player", "Money", "Money", "Add $250,000", "The game's money cheat.", TrainerAction::Money);
    action("trainer.wantedup", "Player", "Police", "Wanted level", "Raise", "The game's wanted level cheat.", TrainerAction::WantedUp);
    action("trainer.wantedclear", "Player", "Police", "Wanted level", "Clear", "The game's cheat that clears the wanted level.", TrainerAction::WantedClear);
    action("trainer.weaponsa", "Player", "Weapons", "Weapon set 1", "Give", "The game's first weapons cheat.", TrainerAction::WeaponsA);
    action("trainer.weaponsb", "Player", "Weapons", "Weapon set 2", "Give", "The game's second weapons cheat.", TrainerAction::WeaponsB);

    {
        Setting a;
        a.id = "trainer.buttoncheat"; a.tab = "Player"; a.group = "The game's button cheats"; a.title = "Cheat";
        a.about = "Entered as if typed on the pad. The game counts it as cheating in its statistics.";
        a.kind = Kind::List; a.fallback = -1;
        a.entries_now = [] {
            std::vector<Entry> out;
            for (const auto &[name, id] : trainer_button_cheats()) out.push_back({name, id});
            return out;
        };
        opts::declare(a);
    }
    button("trainer.buttoncheatgo", "Player", "The game's button cheats", "Enter it", "Enter", "Takes about a second: don't press anything meanwhile.",
           [](int) { if (const int v = opts::current("trainer.buttoncheat"); v >= 0) trainer_command(TrainerCommand::ButtonCheat, v); });

    {
        Setting a;
        a.id = "trainer.vehicle"; a.tab = "Player"; a.group = "Vehicles"; a.title = "Car";
        a.about = "Made by the game's own vehicle cheat, so the game counts it as cheating in its statistics.";
        a.kind = Kind::List; a.fallback = trainer_vehicles().front().second;
        a.entries_now = [] {
            std::vector<Entry> out;
            for (const auto &[name, id] : trainer_vehicles()) out.push_back({name, id});
            return out;
        };
        opts::declare(a);
    }
    button("trainer.vehiclego", "Player", "Vehicles", "Spawn it", "Spawn", "On the road nearest to you, with you beside its door.",
           [](int) { if (const int v = opts::current("trainer.vehicle"); v >= 0) trainer_command(TrainerCommand::SpawnVehicle, v); });

    button("trainer.marker", "Teleport", "Map", "Map marker", "Go", "To the marker you set on the map.", [](int) { trainer_command(TrainerCommand::TeleportMarker); });
    button("trainer.objective", "Teleport", "Map", "Next objective", "Go", "To the current mission's nearest objective on the radar.", [](int) { trainer_command(TrainerCommand::TeleportObjective); });
    button("trainer.road", "Teleport", "Map", "Nearest road", "Go", "Out onto the road nearest to you: handy when you're stuck.", [](int) { trainer_command(TrainerCommand::TeleportNearestRoad); });
    button("trainer.save", "Teleport", "Saved position", "Save position", "Save", "Remembers where you are.", [](int) { trainer_save_position(); });
    button("trainer.return", "Teleport", "Saved position", "Return to position", "Return", "Back to the saved position.", [](int) { trainer_return_to_position(); });

    s = {};
    s.id = "trainer.hour"; s.tab = "World"; s.group = "Time"; s.title = "Hold time of day";
    s.about = "Stops the clock at this hour."; s.kind = Kind::List; s.fallback = -1;
    s.entries = {{"Off", -1}, {"06:00", 6}, {"09:00", 9}, {"12:00", 12}, {"15:00", 15}, {"18:00", 18}, {"21:00", 21}, {"00:00", 0}, {"03:00", 3}};
    s.get_value = [] { return trainer_hold_hour(); };
    s.take = [](int v) { trainer_set_hold_hour(v); };
    opts::declare(s);
    s = {};
    s.id = "trainer.speed"; s.tab = "World"; s.group = "Time"; s.title = "Game speed";
    s.about = "Slows down or speeds up the whole game."; s.kind = Kind::Number; s.lo = 10; s.hi = 300; s.fallback = 100; s.shown_as = "%d%%";
    s.get_value = [] { return trainer_game_speed(); };
    s.take = [](int v) { trainer_set_game_speed(v); };
    opts::declare(s);
    button("trainer.clocknow", "World", "Time", "Set clock to this computer's", "Set", "Sets the game's time to your local time.", [](int) { trainer_command(TrainerCommand::ClockFromComputer); });
    action("trainer.sunny", "World", "Weather", "Sunny", "Set", "Forces this weather.", TrainerAction::WeatherSunny);
    action("trainer.extrasunny", "World", "Weather", "Extra sunny", "Set", "Forces this weather.", TrainerAction::WeatherExtraSunny);
    action("trainer.cloudy", "World", "Weather", "Cloudy", "Set", "Forces this weather.", TrainerAction::WeatherCloudy);
    action("trainer.rainy", "World", "Weather", "Rainy", "Set", "Forces this weather.", TrainerAction::WeatherRainy);
    action("trainer.foggy", "World", "Weather", "Foggy", "Set", "Forces this weather.", TrainerAction::WeatherFoggy);
    hold("trainer.coords", "World", "Screen", "Show coordinates", "Your position, on screen.", TrainerToggle::ShowCoordinates);
}

void test_menu_step_now() {
    static const bool enabled = [] {
        const char *text = std::getenv("LCS_TEST_MENU");
        return text != nullptr && *text == '1';
    }();
    if (!enabled) return;
    static const auto start = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (seconds < 25.0) return;
    if (!host_settings_open()) host_settings_handle(HostSettingsKey::Toggle);
    static int shown = -1;
    const auto pages = opts::tabs();
    const int page = static_cast<int>((seconds - 25.0) / 6.0) % static_cast<int>(pages.size());
    if (page != shown) {
        shown = page;
        opts::open_menu(pages[static_cast<std::size_t>(page)]);
    }
}

}  // namespace

void settings_list_register() { register_options(); }

bool settings_key_capturing() noexcept { return g_capturing_action >= 0; }

void settings_key_capture_poll() { poll_key_capture(); }

void settings_key_capture_cancel() noexcept { g_capturing_action = -1; }

void settings_test_menu_step() { test_menu_step_now(); }

}  // namespace lcs
