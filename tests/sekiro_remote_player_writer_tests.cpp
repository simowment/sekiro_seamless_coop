#include "sekiro_1_06_remote_player_writer.hpp"
#include <iostream>
#include <string>

namespace {

int failures = 0;

void check(bool condition, const char* expression, int line) {
    if (condition) return;
    std::cerr << "line " << line << ": check failed: " << expression << '\n';
    ++failures;
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

void test_create_fails_without_game() {
    std::string error;
    auto writer = Sekiro106RemotePlayerWriter::create(error);
    
    // We are running in a test harness, not inside sekiro.exe.
    // Signature scanning for WorldChrMan must fail, and it should fail gracefully.
    CHECK(!writer.has_value());
    CHECK(!error.empty());
    std::cout << "Graceful failure checked: " << error << '\n';
}

}  // namespace

int main() {
    test_create_fails_without_game();

    if (failures != 0) {
        std::cerr << failures << " remote player writer test(s) failed\n";
        return 1;
    }
    std::cout << "remote player writer tests passed\n";
    return 0;
}
