#include "game_mode.hpp"

#include "coop_rules.hpp"

GameMode game_mode() noexcept { return coop_rules::current().mode; }

void set_game_mode(GameMode mode) noexcept { coop_rules::set_mode_only(mode); }
