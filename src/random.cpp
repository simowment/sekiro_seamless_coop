#include "coop/random.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#elif defined(__linux__)
#include <cerrno>
#include <sys/random.h>
#endif

namespace coop {

bool SystemRandomSource::fill(std::span<std::byte> destination, std::string& error) noexcept {
    error.clear();
#ifdef _WIN32
    while (!destination.empty()) {
        const auto chunk_size = static_cast<unsigned long>(
            std::min<std::size_t>(destination.size(), std::numeric_limits<unsigned long>::max()));
        const NTSTATUS status = BCryptGenRandom(
            nullptr, reinterpret_cast<PUCHAR>(destination.data()), chunk_size,
            BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        if (status < 0) {
            error = "BCryptGenRandom failed";
            return false;
        }
        destination = destination.subspan(chunk_size);
    }
    return true;
#elif defined(__linux__)
    while (!destination.empty()) {
        const auto result = ::getrandom(destination.data(), destination.size(), 0);
        if (result < 0) {
            if (errno == EINTR) continue;
            error = "getrandom failed";
            return false;
        }
        if (result == 0) {
            error = "getrandom returned no data";
            return false;
        }
        destination = destination.subspan(static_cast<std::size_t>(result));
    }
    return true;
#else
    error = "no supported operating-system random source";
    return false;
#endif
}

}  // namespace coop
