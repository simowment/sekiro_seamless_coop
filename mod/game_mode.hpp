#pragma once

// Session gameplay mode, read from sekiro_coop.ini beside the runtime DLL:
//
//   [gameplay]
//   mode=coop        ; coop (default): the other player is an ally
//                    ; pvp: the other player is hostile, can be locked on to and damaged
//
// Read by the runtime itself, so the frozen proxy/runtime config struct is unchanged. Both players
// should use the same mode.

enum class GameMode { coop, pvp };

// Reads the mode once; later calls return the cached value. Any thread.
GameMode game_mode() noexcept;
