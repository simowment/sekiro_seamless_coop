#include "sekiro_1_06_peer_position.hpp"

#include <mutex>

namespace sekiro106 {
namespace peer_position {

namespace {
std::mutex g_mtx;
std::optional<coop::PlayerState> g_latest;
}

void set_latest(std::optional<coop::PlayerState> state) noexcept {
    std::lock_guard<std::mutex> lock(g_mtx);
    g_latest = state;
}

std::optional<coop::PlayerState> get_latest() noexcept {
    std::lock_guard<std::mutex> lock(g_mtx);
    return g_latest;
}

bool has_latest() noexcept {
    std::lock_guard<std::mutex> lock(g_mtx);
    return g_latest.has_value();
}

}  // namespace peer_position
}  // namespace sekiro106
