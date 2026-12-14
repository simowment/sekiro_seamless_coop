#pragma once

#include "auto_update_model.hpp"

#include <string>

namespace auto_update {

enum class UpdatePhase {
    idle,
    checking,
    up_to_date,
    update_available,
    downloading,
    update_staged,
    error,
};

struct UpdateStatus {
    UpdatePhase phase = UpdatePhase::idle;
    std::string current_version = kCurrentVersion;
    std::string latest_version;
    std::string message = "Not checked";
    std::string release_url;
};

// Starts an asynchronous startup check if ui_prefs::current().auto_update is enabled.
// Safe to call from mod_runtime initialization (never runs on DllMain or game thread).
void start_background_check_if_enabled() noexcept;

// Triggers an asynchronous check (and optional download/staging) from the [Insert] menu.
void trigger_check(bool allow_download) noexcept;

// Signals cancellation and joins any active background check before runtime shutdown.
void shutdown() noexcept;

// Thread-safe status snapshot for ImGui menu / diagnostics.
[[nodiscard]] UpdateStatus status() noexcept;

}  // namespace auto_update
