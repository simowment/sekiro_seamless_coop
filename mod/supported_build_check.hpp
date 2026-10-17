#pragma once

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>

// Hashes the host executable and looks it up in sekiro_coop_supported_builds.txt beside
// `runtime_module`. On success `profile_id` names the matching profile; on failure `error`
// explains why and the runtime must stay inert.
bool verify_supported_build(HMODULE runtime_module, std::string& profile_id, std::string& error);
