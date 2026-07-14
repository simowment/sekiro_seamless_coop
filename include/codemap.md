# include/

Parent map: [include/coop/codemap.md](coop/codemap.md)

## Scope

`include/coop/` contains all **game-independent** public headers — transport, session, protocol, clock, logging, interpolation, fault injection.  
Zero knowledge of Sekiro internals, MinHook, or the proxy DLL.

## Consumers

| Consumer | Reference |
|----------|-----------|
| `src/` (core) | Static library — core implementation |
| `mod/` (mod runtime) | Static library — composes core into injected DLL |
| `apps/` (lab harnesses) | Static library — local test executables |
| `tests/` (test suites) | Static library — C++ and Python tests |

## Forbidden Dependencies

- `include/coop/` **must never** import anything from `mod/`, `apps/`, or `tests/`.
- Any file in `include/coop/` must remain buildable in isolation.
- No circular dependencies — all arrows point inward toward `include/coop/`.
