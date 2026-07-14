# Sekiro 1.06 Runtime Facts

## Supported profile

- Profile ID: `sekiro-1.6.0.0`
- Executable: `sekiro.exe` 1.6.0.0, AMD64
- SHA-256: `23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90`
- File size: `68,005,448` bytes (`0x40DAE48`)
- PE `SizeOfImage`: `70,066,176` bytes (`0x42D2000`)
- Compiler/linker toolchain: not independently established. Embedded `vc2015`
  library paths are provenance clues, not sufficient evidence to name the
  executable's exact toolchain.

The private hash-keyed Ghidra workspace under
`analysis/ghidra/23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90/`
and the read-only probes `tools/sekiro_spawn_probe.py` and
`tools/sekiro_transform_probe.py` produced and independently checked these
facts. Private project databases and raw captures are not committed.

## Live-verified local-player reader

- `WorldChrMan` pattern: `48 8B 35 ?? ?? ?? ?? 44 0F 28 18`
- Required match count: exactly one
- Resolved `WorldChrMan` RVA: `0x3D7A1E0`
- World local-player offset: `0x88`
- Local-player modules offset: `0x1FF8`
- Physics-module offset: `0x68`
- Physics transform offset: `0x74`
- Transform bytes read: `0x18`
- Position offsets within the transform: `0x0C`, `0x10`, `0x14`

Runtime validation checks the executable fingerprint before active-role setup,
scans only the bounded `.text` section, requires exactly one signature match,
verifies the resolved RVA, guards every pointer read, and rejects pointer swaps
or non-finite/out-of-range values.

An independent process probe and the network observer matched the same live,
read-only local transform. This verifies only local-player observation; it does
not verify object creation, destruction, or write safety.

## Failed forwarding candidate

- Update callsite RVA: `0xA7A275`
- Expected rel32 target RVA: `0xA7A9F0`
- Expected target prologue pattern:
  `48 8B C4 57 48 81 EC 90 00 00 00`
- One direct callsite prepares an RCX context candidate. The full argument list,
  return contract, execution thread, and target semantics are not established.

The former runtime validated both executable ranges, the `E8` rel32 instruction
and target, and the prologue pattern before MinHook setup. During the first live
canary, installation succeeded at title. No callback telemetry appeared, and
Sekiro crashed when the test entered the world. No crash dump was captured, so
the fault cannot be assigned to the callback, trampoline, ABI assumption,
reader, or another concurrent path. The detour implementation and MinHook
dependency were removed. The RVAs above remain offline analysis candidates only.

## Unknown and prohibited assumptions

- The target is not established as a native `c0000` spawn/despawn API.
- Native character ownership, insertion, destruction, and lifecycle remain
  unknown.
- No game-memory write or game-thread mailbox is authorized by these facts.
- No object may be fabricated, copied from the local player, or inserted into
  game-owned lists from this evidence.
