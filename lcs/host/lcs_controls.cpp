#include "lcs_controls.hpp"
#include "lcs_free_aim.hpp"
#include "lcs_free_aim_trace.hpp"
#include "lcs_menu.hpp"
#include "lcs_mouse.hpp"
#include "lcs_frame_limit.hpp"

#include "lcs_render_config.hpp"
#include "psprecomp/runtime.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <chrono>

namespace lcs {
namespace {

std::atomic<int> g_axis_x{0};
std::atomic<int> g_axis_y{0};
std::atomic<std::uint8_t> g_host_accelerate{0};
std::atomic<std::uint8_t> g_host_brake{0};
std::atomic<std::int64_t> g_last_vehicle_read_ms{0};
std::atomic<std::int64_t> g_last_camera_read_ms{0};
std::atomic<std::int64_t> g_last_mouse_camera_ms{0};
std::atomic<std::int32_t> g_mouse_camera_dx{0};
std::atomic<std::int32_t> g_mouse_camera_dy{0};
std::atomic<std::int64_t> g_last_mouse_camera_take_ms{0};
std::atomic<std::int64_t> g_last_aim_ms{0};
std::atomic<bool> g_free_aim{false};
std::atomic<std::int64_t> g_free_aim_ms{0};  // when the on-foot code last said whether the player aims

constexpr std::uint32_t kPadCross = 42u;
constexpr std::uint32_t kPadSquare = 38u;
constexpr std::uint32_t kPadRightShoulder = 14u;
constexpr std::uint32_t kPadLeftShoulder = 10u;

std::int64_t now_ms() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool modern_scheme() noexcept {
    static const bool value = [] {
        const LcsConfiguration &config = lcs_render_configuration();
        return config.initialized && config.controls.modern_control_scheme;
    }();
    return value;
}

}  // namespace

bool lcs_frame_limiter_unlocked() noexcept {
    const LcsConfiguration &config = lcs_render_configuration();
    return config.initialized && config.timing.frame_rate > 30u;
}

// The mouse turns the camera itself for this long after it last moved; then the game's own camera has it again, which
// swings it back behind the vehicle (the PSP had no second stick). Behind a vehicle that is 1.5 s by default
// (Controls.CarCameraReturn); on foot half a second, as before. The right stick and Center camera give the camera back
// at once (lcs_mouse_camera_release). On foot the game's camera still turns toward where the player walks:
// that isn't the turn this replaces.
static bool mouse_camera_active() noexcept {
    if (!lcs_camera_hook_enabled()) return false;
    const std::int64_t last = g_last_mouse_camera_ms.load(std::memory_order_relaxed);
    if (last == 0) return false;
    const LcsConfiguration &config = lcs_render_configuration();
    const std::int32_t tenths = config.initialized && lcs_player_in_vehicle() ? config.controls.car_camera_return_tenths : 5;
    return tenths < 0 || now_ms() - last <= static_cast<std::int64_t>(tenths) * 100;
}

void lcs_mouse_camera_release() noexcept { g_last_mouse_camera_ms.store(0, std::memory_order_relaxed); }

void lcs_add_mouse_camera_delta(int dx, int dy) noexcept {
    if (dx == 0 && dy == 0) return;
    const std::int64_t now = now_ms();
    if (now - g_last_mouse_camera_take_ms.load(std::memory_order_relaxed) > 200) {
        g_mouse_camera_dx.store(0, std::memory_order_relaxed);
        g_mouse_camera_dy.store(0, std::memory_order_relaxed);
    }
    g_mouse_camera_dx.fetch_add(dx, std::memory_order_relaxed);
    g_mouse_camera_dy.fetch_add(dy, std::memory_order_relaxed);
    g_last_mouse_camera_ms.store(now, std::memory_order_relaxed);
}

static float take_mouse_angle(std::atomic<std::int32_t> &counts, float sign) noexcept {
    static const float radians_per_count = [] {
        const LcsConfiguration &config = lcs_render_configuration();
        const std::uint32_t sensitivity = config.initialized ? config.controls.mouse_sensitivity : 20u;
        return static_cast<float>(sensitivity) * 0.0001f;
    }();
    g_last_mouse_camera_take_ms.store(now_ms(), std::memory_order_relaxed);
    const int delta = counts.exchange(0, std::memory_order_relaxed);
    return sign * static_cast<float>(delta) * radians_per_count;
}

// Up is up for the mouse unless the game's own Invert Look or Controls.InvertCameraY is on, as for the stick:
// either one, or both, inverts it. Read each time, so the game's setting applies at once.
static float pitch_sign() noexcept {
    const LcsConfiguration &config = lcs_render_configuration();
    const bool inverted = (config.initialized && config.controls.invert_camera_y) || lcs_game_invert_look();
    return inverted ? 1.0f : -1.0f;
}

static float mouse_camera_speed(std::atomic<std::int32_t> &counts, float sign,
                                float game_speed, float timestep) noexcept {
    lcs_camera_tick();
    if (!mouse_camera_active()) return game_speed;
    if (!(timestep > 0.0f)) return 0.0f;
    return take_mouse_angle(counts, sign) / timestep;
}

static float mouse_camera_angle(std::atomic<std::int32_t> &counts, float sign,
                                float game_angle) noexcept {
    lcs_camera_tick();
    if (!mouse_camera_active()) return game_angle;
    return take_mouse_angle(counts, sign);
}

float lcs_mouse_camera_turn_speed(float game_speed, float timestep) noexcept {
    return mouse_camera_speed(g_mouse_camera_dx, -1.0f, game_speed, timestep);
}

float lcs_mouse_camera_pitch_speed(float game_speed, float timestep) noexcept {
    return mouse_camera_speed(g_mouse_camera_dy, pitch_sign(), game_speed, timestep);
}

float lcs_mouse_vehicle_camera_axis_x(float game_axis) noexcept {
    return mouse_camera_angle(g_mouse_camera_dx, 1.0f, game_axis * 0.0003f) / 0.0003f;
}

float lcs_mouse_vehicle_camera_axis_y(float game_axis) noexcept {
    return mouse_camera_angle(g_mouse_camera_dy, pitch_sign(), game_axis * 0.0003f) / 0.0003f;
}

float lcs_camera_smoothing(float keep) noexcept {
    static const float smoothing = [] {
        const LcsConfiguration &config = lcs_render_configuration();
        return config.initialized ? static_cast<float>(config.controls.camera_smoothing) / 100.0f : 1.0f;
    }();
    if (smoothing >= 1.0f || !mouse_camera_active()) return keep;
    return keep * smoothing;
}

float lcs_mouse_camera_turn_angle(float game_angle) noexcept {
    return mouse_camera_angle(g_mouse_camera_dx, -1.0f, game_angle);
}

float lcs_mouse_camera_pitch_angle(float game_angle) noexcept {
    return mouse_camera_angle(g_mouse_camera_dy, pitch_sign(), game_angle);
}

static float mouse_aim_angle(std::atomic<std::int32_t> &counts, float sign, float game_angle,
                             float fov) noexcept {
    if (!mouse_camera_active()) return game_angle;
    const float zoom = fov > 0.0f ? fov / 80.0f : 1.0f;
    return take_mouse_angle(counts, sign) * zoom;
}

float lcs_mouse_aim_turn_angle(float game_angle, float fov) noexcept {
    g_last_aim_ms.store(now_ms(), std::memory_order_relaxed);
    return mouse_aim_angle(g_mouse_camera_dx, -1.0f, game_angle, fov);
}

float lcs_mouse_aim_pitch_angle(float game_angle, float fov) noexcept {
    return mouse_aim_angle(g_mouse_camera_dy, pitch_sign(), game_angle, fov);
}

// Read each time, so that changing it in Settings applies at once.
bool lcs_auto_aim() noexcept {
    const LcsConfiguration &config = lcs_render_configuration();
    return !config.initialized || config.controls.auto_aim;
}

bool lcs_free_aim_weapon(std::uint32_t weapon_type) noexcept {
    return !lcs_auto_aim() && ((weapon_type >= 17u && weapon_type <= 27u) || (weapon_type >= 31u && weapon_type <= 33u));
}

namespace {
struct FreeAimShot {
    float gun[3]{};
    float ray_start[3]{};
    bool noted{};
};
FreeAimShot g_free_aim_shot;  // game thread only
}  // namespace

void lcs_free_aim_note_shot(const float (&gun)[3], const float (&ray_start)[3]) noexcept {
    for (int i = 0; i < 3; ++i) {
        g_free_aim_shot.gun[i] = gun[i];
        g_free_aim_shot.ray_start[i] = ray_start[i];
    }
    g_free_aim_shot.noted = true;
}

bool lcs_free_aim_trace_from_gun(const float (&start)[3], float (&gun)[3]) noexcept {
    if (!g_free_aim_shot.noted) return false;
    for (int i = 0; i < 3; ++i)
        if (std::bit_cast<std::uint32_t>(start[i]) != std::bit_cast<std::uint32_t>(g_free_aim_shot.ray_start[i])) return false;
    for (int i = 0; i < 3; ++i) gun[i] = g_free_aim_shot.gun[i];
    return true;
}

void lcs_set_free_aim(bool active) noexcept {
    g_free_aim.store(active, std::memory_order_relaxed);
    g_free_aim_ms.store(now_ms(), std::memory_order_relaxed);
}

// Only the on-foot player code says whether the player aims, each frame. When it stops running (a menu, a vehicle, a
// cutscene) with the aim button held, the state lapses instead of staying on.
bool lcs_free_aim_active() noexcept {
    return !lcs_auto_aim() && g_free_aim.load(std::memory_order_relaxed) &&
           now_ms() - g_free_aim_ms.load(std::memory_order_relaxed) < 100;
}

bool lcs_free_aim_shoulder(float (&source)[3], const float (&front)[3], const float (&player)[3], float &fov) noexcept {
    constexpr float kSide = 0.45f;      // to the right of the player
    constexpr float kHeight = 0.6f;     // above the player's middle, about the shoulder
    constexpr float kDistance = 2.0f;   // behind that point
    constexpr float kFov = 60.0f;
    constexpr float kEaseSeconds = 0.25f;
    static float blend = 0.0f;
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const float step = std::min(std::chrono::duration<float>(now - last).count(), 0.1f) / kEaseSeconds;
    last = now;
    blend = std::clamp(blend + (lcs_free_aim_active() ? step : -step), 0.0f, 1.0f);
    if (blend <= 0.0f) return false;
    const float t = blend * blend * (3.0f - 2.0f * blend);  // smooth start and end

    const float flat = std::hypot(front[0], front[1]);
    if (flat < 1e-4f) return false;
    const float right[3] = {front[1] / flat, -front[0] / flat, 0.0f};
    const float pivot[3] = {player[0] + right[0] * kSide, player[1] + right[1] * kSide, player[2] + kHeight};
    // Where the game put the camera already says how close a wall lets it be: never further than that.
    const float game_distance = std::sqrt((source[0] - player[0]) * (source[0] - player[0]) +
                                          (source[1] - player[1]) * (source[1] - player[1]) +
                                          (source[2] - player[2]) * (source[2] - player[2]));
    const float distance = std::min(kDistance, std::max(game_distance, 0.5f));
    for (int i = 0; i < 3; ++i) {
        const float shoulder = pivot[i] - front[i] * distance;
        source[i] += (shoulder - source[i]) * t;
    }
    fov += (kFov - fov) * t;
    return true;
}

bool lcs_player_aiming() noexcept {
    const std::int64_t last = g_last_aim_ms.load(std::memory_order_relaxed);
    return last != 0 && now_ms() - last < 250;
}

bool lcs_camera_hook_enabled() noexcept {
    static const bool value = [] {
        const LcsConfiguration &config = lcs_render_configuration();
        return config.initialized && config.controls.camera_stick;
    }();
    return value;
}

int lcs_camera_axis_x() noexcept {
    return g_axis_x.load(std::memory_order_relaxed);
}

int lcs_camera_axis_y() noexcept {
    return g_axis_y.load(std::memory_order_relaxed);
}

void lcs_camera_tick() noexcept {
    g_last_camera_read_ms.store(now_ms(), std::memory_order_relaxed);
}

bool lcs_camera_in_use() noexcept {
    const std::int64_t last = g_last_camera_read_ms.load(std::memory_order_relaxed);
    return (last != 0 && now_ms() - last < 250) || lcs_player_in_vehicle();
}

void lcs_camera_set_axes(int x, int y) noexcept {
    g_axis_x.store(std::clamp(x, -127, 127), std::memory_order_relaxed);
    g_axis_y.store(std::clamp(y, -127, 127), std::memory_order_relaxed);
    // Walls, part 1 of 2: on its own probably good enough (part 2, the way he walks there: lcs_follow_camera_updated).
    // The follow camera pulls itself in toward the player at a wall only while its stick turns it; otherwise it turns
    // away from walls beside him and puts the camera at its full distance, inside the wall, keeping its last place that
    // fitted. A mouse turn is neither, so the camera stood at the wall while its heading turned on, the player walked
    // away from it, and it caught up in a rush, at times close enough to look first person. While the mouse turns the
    // camera on foot, and 300 ms after (a slow hand's frames without a count), the update takes the stick's path. This
    // runs at each pad read, before the frame's camera update.
    const std::int64_t last = g_last_mouse_camera_ms.load(std::memory_order_relaxed);
    if (last != 0 && now_ms() - last <= 300 && lcs_camera_hook_enabled() && !lcs_player_in_vehicle() &&
        !lcs_menu_active())
        lcs_camera_use_stick_path();
}

// Walls, part 2 of 2: the way the player walks there. Part 1 (lcs_camera_set_axes) is probably good enough on its own;
// this makes it feel slightly better. The player's control turns him to the stick's angle minus the camera's heading
// (TheCamera +336, 0x08B833F0; generated_unit_0107 at 0x089B3BF4 and 0x089B3D20), which CCamera::Process measures from
// the frame's camera after the camera's update. At a wall the follow camera is pulled in along its heading, then its
// near plane's fit (0x088FC250) pushes the camera out of the wall, along it: measured while walking along a building,
// 30 to 70 degrees off the heading the mouse or stick had turned it to. Forward walked him that way, along the wall,
// so the camera stayed pulled in, close enough to look first person, until the wall ended. With the camera stick on,
// the controls take the follow camera's own heading (beta) instead, so forward walks him where the camera was turned,
// out from the wall, and the camera comes back out with him. Away from walls the two are the same.
namespace {

bool g_follow_camera_pending = false;
float g_follow_camera_aim = 0.0f;      // the controls' heading for beta: TheCamera +336's measure of -(cos, sin)
float g_follow_camera_heading = 0.0f;  // TheCamera +336's measure of the follow camera's Front

float wrap_angle(float angle) noexcept {
    constexpr float kPi = 3.14159265f;
    return std::remainder(angle, 2.0f * kPi);  // -pi .. pi
}

}  // namespace

void lcs_follow_camera_updated(float beta, float front_x, float front_y) noexcept {
    g_follow_camera_pending = std::isfinite(beta) && std::isfinite(front_x) && std::isfinite(front_y);
    // Beta is the angle from +x of the direction from the player to the camera, so the camera looks along
    // -(cos beta, sin beta).
    g_follow_camera_aim = std::atan2(-std::cos(beta), -std::sin(beta));
    g_follow_camera_heading = std::atan2(front_x, front_y);
}

float lcs_camera_walk_heading(std::uint32_t camera, float heading) noexcept {
    constexpr std::uint32_t kTheCamera = 0x08B832A0u;
    constexpr float kSameCamera = 0.0175f;  // one degree
    if (!g_follow_camera_pending) return heading;
    g_follow_camera_pending = false;
    // Only when the frame's camera is the follow camera's own: not between two cameras, nor shaken.
    if (camera != kTheCamera || !lcs_camera_hook_enabled() || !std::isfinite(heading) ||
        std::fabs(wrap_angle(heading - g_follow_camera_heading)) > kSameCamera)
        return heading;
    return g_follow_camera_aim;
}

std::uint32_t lcs_accelerate_pad_offset() noexcept {
    return modern_scheme() ? kPadRightShoulder : kPadCross;
}

std::uint32_t lcs_brake_pad_offset() noexcept {
    return modern_scheme() ? kPadLeftShoulder : kPadSquare;
}

std::uint8_t lcs_host_accelerate() noexcept { return g_host_accelerate.load(std::memory_order_relaxed); }
std::uint8_t lcs_host_brake() noexcept { return g_host_brake.load(std::memory_order_relaxed); }

void lcs_set_host_drive_inputs(bool accelerate, bool brake,
                               std::uint8_t throttle, std::uint8_t brake_pressure) noexcept {
    g_host_accelerate.store(accelerate ? 255u : throttle, std::memory_order_relaxed);
    g_host_brake.store(brake ? 255u : brake_pressure, std::memory_order_relaxed);
}

void lcs_note_vehicle_control_read() noexcept {
    g_last_vehicle_read_ms.store(now_ms(), std::memory_order_relaxed);
}

bool lcs_player_in_vehicle() noexcept {
    const std::int64_t last = g_last_vehicle_read_ms.load(std::memory_order_relaxed);
    return last != 0 && now_ms() - last < 250;
}

}
