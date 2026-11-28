#pragma once
#include "psprecomp/runtime.hpp"

#include <cstdint>

namespace lcs {

void lcs_menu_init(psprecomp::Runtime &runtime);
[[nodiscard]] bool lcs_menu_active();
// The game's own Invert Look (pause menu, Controls), which the game applies to the camera stick itself.
[[nodiscard]] bool lcs_game_invert_look() noexcept;
// Game thread, before the camera's update: the on-foot follow camera takes its camera stick's path at a wall this frame
// (pulled in toward the player) instead of being put inside the wall and kept at its last place.
void lcs_camera_use_stick_path() noexcept;
void lcs_menu_begin();
void lcs_menu_end();
void lcs_menu_enqueue();
void lcs_set_ge_command(std::uint32_t address);
[[nodiscard]] bool lcs_menu_command();

}
