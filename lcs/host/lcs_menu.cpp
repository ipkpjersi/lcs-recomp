#include "lcs_menu.hpp"

namespace lcs {
namespace {

psprecomp::Runtime *g_runtime{};
std::uint32_t g_pending_begin{};
std::uint32_t g_pending_end{};
std::uint32_t g_menu_begin{};
std::uint32_t g_menu_end{};
std::uint32_t g_command{};

std::uint32_t ge_list_write_pointer() {
    return g_runtime->memory().load32(0x08B8EBD0u) & 0x0FFFFFFFu;
}

}  // namespace

void lcs_menu_init(psprecomp::Runtime &runtime) { g_runtime = &runtime; }

bool lcs_menu_active() {
    return g_runtime != nullptr && g_runtime->memory().load8(0x08B8EE51u) != 0u;
}

// The byte the game's camera checks right after reading the camera stick (US 1.05, generated_unit_0165: the load of
// 0x08B562F3 after lcs_camera_axis_y). The game flips the stick's up / down while it is set, which is its normal look:
// it is set with Invert Look off and clear with it on (the mouse came out inverted with Invert Look off, read the
// other way round).
bool lcs_game_invert_look() noexcept {
    return g_runtime != nullptr && g_runtime->memory().load8(0x08B562F3u) == 0u;
}

// Walls, part 1 of 2 (lcs_camera_set_axes). The follow camera's count of updates to keep a camera pulled in at a wall
// (US 1.05: 0x08B35C74; set to 2 after a pull-in and counted down by the on-foot follow camera's update,
// generated_unit_0059). While it or the camera stick is non-zero, the update skips the five lines that turn the camera
// away from a wall beside the player, and runs the line of sight that pulls the camera in toward him.
void lcs_camera_use_stick_path() noexcept {
    if (g_runtime == nullptr) return;
    psprecomp::GuestMemory &memory = g_runtime->memory();
    if (memory.load32(0x08B35C74u) == 0u) memory.store32(0x08B35C74u, 1u);
}

void lcs_menu_begin() { g_pending_begin = ge_list_write_pointer(); }

void lcs_menu_end() { g_pending_end = ge_list_write_pointer(); }

void lcs_menu_enqueue() {
    g_menu_begin = g_pending_begin;
    g_menu_end = g_pending_end;
    g_pending_begin = g_pending_end = 0u;
}

void lcs_set_ge_command(std::uint32_t address) { g_command = address; }

bool lcs_menu_command() { return g_command >= g_menu_begin && g_command < g_menu_end; }

}
