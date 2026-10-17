#include "supported_build_check.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include <bcrypt.h>

namespace {

constexpr wchar_t kSupportedBuildsManifestName[] = L"sekiro_coop_supported_builds.txt";
constexpr std::string_view kSupportedBuildsManifestHeader =
    "sekiro-coop-supported-builds-v1";
constexpr std::size_t kSha256DigestSize = 32;
constexpr std::size_t kSha256HexSize = kSha256DigestSize * 2;
constexpr std::size_t kMaxSupportedBuildsManifestSize = 64 * 1024;
constexpr std::size_t kHashReadBufferSize = 64 * 1024;

bool is_upper_hex_sha256(std::string_view value) noexcept {
    if (value.size() != kSha256HexSize) return false;
    for (const char character : value) {
        const bool digit = character >= '0' && character <= '9';
        const bool upper_hex = character >= 'A' && character <= 'F';
        if (!digit && !upper_hex) return false;
    }
    return true;
}

bool is_profile_id(std::string_view value) noexcept {
    if (value.empty() || value.size() > 64) return false;
    for (const char character : value) {
        const bool alphanumeric = (character >= 'a' && character <= 'z') ||
                                  (character >= 'A' && character <= 'Z') ||
                                  (character >= '0' && character <= '9');
        if (!alphanumeric && character != '-' && character != '_' && character != '.') {
            return false;
        }
    }
    return true;
}

bool hash_file_sha256(const std::filesystem::path& path, std::string& digest,
                    std::string& error) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING,
                                    FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = "cannot open executable for hashing";
        return false;
    }

    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    DWORD object_size{};
    DWORD property_size{};
    std::vector<UCHAR> hash_object;
    std::array<UCHAR, kSha256DigestSize> hash_bytes{};
    std::array<char, kHashReadBufferSize> buffer{};

    auto cleanup = [&]() noexcept {
        if (hash != nullptr) BCryptDestroyHash(hash);
        if (algorithm != nullptr) BCryptCloseAlgorithmProvider(algorithm, 0);
        CloseHandle(file);
    };

    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0 ||
        BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                          reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size),
                          &property_size, 0) != 0 ||
        object_size == 0) {
        cleanup();
        error = "cannot initialize SHA-256 provider";
        return false;
    }

    hash_object.resize(object_size);
    if (BCryptCreateHash(algorithm, &hash, hash_object.data(), object_size,
                         nullptr, 0, 0) != 0) {
        cleanup();
        error = "cannot create SHA-256 hash";
        return false;
    }

    while (true) {
        DWORD count{};
        if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()),
                      &count, nullptr)) {
            cleanup();
            error = "cannot read executable for hashing";
            return false;
        }
        if (count == 0) break;
        if (
            BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()),
                           count, 0) != 0) {
            cleanup();
            error = "cannot update executable SHA-256";
            return false;
        }
    }
    if (BCryptFinishHash(hash, hash_bytes.data(),
                         static_cast<ULONG>(hash_bytes.size()), 0) != 0) {
        cleanup();
        error = "cannot finish executable SHA-256";
        return false;
    }
    cleanup();

    constexpr char kHexDigits[] = "0123456789ABCDEF";
    digest.resize(kSha256HexSize);
    for (std::size_t index = 0; index < hash_bytes.size(); ++index) {
        const auto byte = hash_bytes[index];
        digest[index * 2] = kHexDigits[byte >> 4U];
        digest[index * 2 + 1] = kHexDigits[byte & 0x0FU];
    }
    return true;
}

}  // namespace

bool verify_supported_build(HMODULE runtime_module, std::string& profile_id, std::string& error) {
    profile_id.clear();
    std::array<wchar_t, 32'768> executable_path{};
    const DWORD executable_length = GetModuleFileNameW(
        nullptr, executable_path.data(), static_cast<DWORD>(executable_path.size()));
    if (executable_length == 0 ||
        executable_length >= static_cast<DWORD>(executable_path.size())) {
        error = "cannot locate the host executable";
        return false;
    }

    std::array<wchar_t, 32'768> runtime_path{};
    const DWORD runtime_length = GetModuleFileNameW(
        runtime_module, runtime_path.data(), static_cast<DWORD>(runtime_path.size()));
    if (runtime_length == 0 ||
        runtime_length >= static_cast<DWORD>(runtime_path.size())) {
        error = "cannot locate the runtime module";
        return false;
    }

    const std::filesystem::path manifest_path =
        std::filesystem::path(runtime_path.data()).parent_path() /
        kSupportedBuildsManifestName;
    std::error_code size_error;
    const auto manifest_size = std::filesystem::file_size(manifest_path, size_error);
    if (size_error) {
        error = "supported-build manifest is missing or unreadable";
        return false;
    }
    if (manifest_size == 0 || manifest_size > kMaxSupportedBuildsManifestSize) {
        error = "supported-build manifest size is invalid";
        return false;
    }

    std::ifstream manifest(manifest_path, std::ios::binary);
    if (!manifest) {
        error = "supported-build manifest is unreadable";
        return false;
    }

    std::string executable_hash;
    if (!hash_file_sha256(executable_path.data(), executable_hash, error)) return false;

    std::string line;
    if (!std::getline(manifest, line)) {
        error = "supported-build manifest is empty";
        return false;
    }
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != kSupportedBuildsManifestHeader) {
        error = "supported-build manifest header is invalid";
        return false;
    }

    std::vector<std::string> profiles;
    std::vector<std::string> hashes;
    bool supported = false;
    std::size_t parsed_size = line.size() + 1;
    while (std::getline(manifest, line)) {
        parsed_size += line.size() + 1;
        if (parsed_size > kMaxSupportedBuildsManifestSize) {
            error = "supported-build manifest exceeds the size limit";
            return false;
        }
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto separator = line.find(' ');
        if (separator == std::string::npos || line.find(' ', separator + 1) != std::string::npos) {
            error = "supported-build manifest record is malformed";
            return false;
        }
        const std::string profile = line.substr(0, separator);
        const std::string hash_text = line.substr(separator + 1);
        if (!is_profile_id(profile) || !is_upper_hex_sha256(hash_text)) {
            error = "supported-build manifest record is invalid";
            return false;
        }
        for (std::size_t index = 0; index < profiles.size(); ++index) {
            if (profiles[index] == profile || hashes[index] == hash_text) {
                error = "supported-build manifest contains a duplicate";
                return false;
            }
        }
        profiles.push_back(profile);
        hashes.push_back(hash_text);
        if (hash_text == executable_hash) {
            supported = true;
            profile_id = profile;
        }
    }
    if (!manifest.eof()) {
        error = "supported-build manifest read failed";
        return false;
    }
    if (profiles.empty()) {
        error = "supported-build manifest has no records";
        return false;
    }
    if (!supported) {
        error = "host executable is not in the supported-build manifest";
        return false;
    }
    return true;
}
