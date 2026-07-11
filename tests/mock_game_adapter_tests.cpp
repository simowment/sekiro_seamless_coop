#include "coop/clock.hpp"
#include "coop/mock_game_adapter.hpp"

#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

using namespace std::chrono_literals;

int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (condition) return;
    std::cerr << "line " << line << ": check failed: " << expression << '\n';
    ++failures;
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

class ManualClock final : public coop::IClock {
public:
    [[nodiscard]] TimePoint now() const noexcept override { return now_; }
    void advance(std::chrono::milliseconds amount) { now_ += amount; }

private:
    TimePoint now_{};
};

bool close(float first, float second) { return std::abs(first - second) <= 0.0001F; }

void test_deterministic_player_paths() {
    auto clock = std::make_shared<ManualClock>();
    coop::MockGameAdapter host(coop::SessionRole::host, clock);
    coop::MockGameAdapter client(coop::SessionRole::client, clock);

    const auto host_start = host.read_local_player();
    const auto host_repeat = host.read_local_player();
    const auto client_start = client.read_local_player();
    CHECK(host_start == host_repeat);
    CHECK(close(host_start.position.x, -client_start.position.x));
    CHECK(close(host_start.position.z, -client_start.position.z));

    clock->advance(1000ms);
    const auto host_later = host.read_local_player();
    CHECK(host_later.sample_time_ms == 1000);
    CHECK(host_later.position != host_start.position);

    host.present_remote_player(client_start);
    CHECK(host.presented_samples() == 1);
}

void test_null_clock_is_rejected() {
    bool threw = false;
    try {
        coop::MockGameAdapter invalid(coop::SessionRole::host, nullptr);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

}  // namespace

int main() {
    test_deterministic_player_paths();
    test_null_clock_is_rejected();
    if (failures != 0) {
        std::cerr << failures << " mock game-adapter test(s) failed\n";
        return 1;
    }
    std::cout << "mock game-adapter tests passed\n";
    return 0;
}
