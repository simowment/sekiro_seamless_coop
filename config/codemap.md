# config/

Shipped runtime configuration — placed beside `dinput8.dll` in the game directory.

## Responsibility

Provide user-settable network parameters and a build-profile allowlist that gates
active role initialization. Both files are resolved relative to the proxy DLL
directory at run time.

## Shipped files

| File | Consumer | Purpose |
|------|----------|---------|
| `sekiro_coop.ini` | `dinput8_proxy.cpp` (`GetPrivateProfileStringW`) | INI-format network config: role, ports, remote host, display name |
| `sekiro_coop_supported_builds.txt` | `mod_runtime.cpp` (`verify_supported_build`) | Profile allowlist: header + `profile_id SHA256_HEX` records |

Neither file is mandatory. Absence degrades gracefully:
- No/malformed ini → role stays `disabled` (networking off).
- No/unreadable manifest → `kSekiroCoopRuntimeUnsupportedBuild` returned; networking off.

## Design

### sekiro_coop.ini — semantics

`[network]` section only.

| Key | Type | Default | Constraints |
|-----|------|---------|-------------|
| `role` | string | `disabled` | One of `host`, `client`, `disabled`. Reject any other value. |
| `local_port` | uint16 | `27050` (host) / `0` (client/disabled) | Strict decimal uint16 parse. Reject empty, non-digit, overflow. |
| `remote_port` | uint16 | `27050` | Same strict parse. Client role requires nonzero. |
| `remote_host` | string | `127.0.0.1` | Max 255 printable ASCII chars. Reject empty, non-printable, non-ASCII. |
| `display_name` | string | `Wolf` | Max 32 printable ASCII chars. Same validation. |

Parsed in `dinput8_proxy.cpp` via `GetPrivateProfileStringW`. On any validation
failure, `config_valid` is set false and role stays `disabled`. All diagnostics
go to `OutputDebugStringW`.

### sekiro_coop_supported_builds.txt — profile allowlist

```
sekiro-coop-supported-builds-v1
sekiro-1.6.0.0 23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90
```

Format:
- **Line 1**: header `sekiro-coop-supported-builds-v1` (must match exactly).
- **Subsequent lines**: `<profile_id> <SHA256_HEX>` — space-separated, one per line.
  - `profile_id`: alphanumeric + `-`, `_`, `.` only, 1–64 chars.
  - `SHA256_HEX`: exactly 64 uppercase hex characters (`[0-9A-F]{64}`).
- Max file size: 64 KiB. Reject larger.
- Duplicate profile IDs or duplicate hashes are rejected.
- Empty files or files with only a header (no records) are rejected.

At initialization (`mod_runtime.cpp::verify_supported_build`):
1. Locates manifest relative to the runtime DLL directory.
2. Validates header, parses every record.
3. SHA-256 hashes the host `.exe` (via `BCrypt` API).
4. If the host hash matches any record, the corresponding `profile_id` is returned.
5. If no match → return `kSekiroCoopRuntimeUnsupportedBuild` (error code 5).

The `profile_id` is then compared against the expected build-specific constant:
- `SEKIRO_COOP_TEST_BUILD` builds expect `test-harness`.
- Production builds expect `sekiro-1.6.0.0`.
- Mismatch → also rejected with `kSekiroCoopRuntimeUnsupportedBuild`.

## Resolution

Both files are siblings of the proxy DLL, resolved via `GetModuleFileNameW`:

```
[dinput8.dll directory]\sekiro_coop.ini
[dinput8.dll directory]\sekiro_coop_supported_builds.txt
```

- `dinput8_proxy.cpp` computes the ini path from its own module handle before
  overwriting the path buffer with the runtime DLL name.
- `mod_runtime.cpp` computes the manifest path from `g_module` (the runtime DLL
  handle, set during `DLL_PROCESS_ATTACH`). The runtime DLL lives in the same
  directory as the proxy, so this resolves to the same directory.

## Fail-closed behavior

| Condition | Effect | Diagnostic |
|-----------|--------|------------|
| ini absent / path too long | `role` stays `disabled` | `OutputDebugStringW` ini path too long |
| Invalid `role=` value | `config_valid=false` → role stays disabled | Logged |
| Malformed/truncated port | `config_valid=false` → role stays disabled | Logged |
| Non-ASCII/too-long host/name | `config_valid=false` → role stays disabled | Logged |
| Client role with `remote_port=0` | `config_valid=false` → role stays disabled | Logged |
| Manifest missing/unreadable | Init returns `kSekiroCoopRuntimeUnsupportedBuild` (5) | Logged |
| Manifest header mismatch | Init returns 5 | Logged |
| Host exe SHA-256 not in manifest | Init returns 5 | `host executable is not in the supported-build manifest` |
| Profile ID mismatch (test vs prod) | Init returns 5 | Logged |

In every failure case, `DirectInput8Create` forwarding still succeeds (the proxy
remains functional). Runtime initialization failure never breaks the host game.

## Integration

All consumers are in `mod/`:
- `dinput8_proxy.cpp` — reads INI, populates `SekiroCoopRuntimeConfig`, calls
  `sekiro_coop_runtime_initialize`. The config struct is a frozen ABI contract
  (312 bytes, defined in `runtime_abi.hpp`).
- `mod_runtime.cpp` — reads manifest, hashes host exe, validates profile.
  Called during `sekiro_coop_runtime_initialize` before session start.
- `tools/sekiro_lifecycle_probe.ps1` and `tests/repeated_proxy_process_test.py`
  reference the supported-builds filename for fixture/validation purposes.
