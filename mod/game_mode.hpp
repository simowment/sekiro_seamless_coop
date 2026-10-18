#pragma once

// Session gameplay mode. The starting value comes from sekiro_coop.ini beside the runtime DLL:
//
//   [gameplay]
//   mode=coop        ; coop (default): the other player is an ally
//                    ; pvp: the other player is hostile, can be locked on to and damaged
//
// It can be changed at runtime from the co-op menu; the host's mode is authoritative and sent to
// the client (mod_messages). Read by the runtime itself, so the frozen proxy/runtime config struct
// is unchanged.

enum class GameMode { coop, pvp };

// Any thread.
GameMode game_mode() noexcept;
void set_game_mode(GameMode mode) noexcept;
