# Rules for implementation agents

Every agent reads this file plus the documents named in its brief.

## Clean room
- Work from `docs/` only. Do not look for, open or rebuild the legacy firmware
  sources or git history. Where the docs are silent, decide sensibly and say so
  in your report. Where they conflict with this file or `spec/`, `spec/` wins;
  report the conflict.
- Never copy code from the docs' descriptions of legacy behaviour; design it
  yourself. Do not reproduce anything listed in `docs/issues.md`.

## Ownership
- You own ONLY the directories named in your brief (normally
  `components/<name>/` and `test/test_<name>/`, plus uniquely named files in
  `test/fakes/`). Do not edit anything else.
- Never edit `e4x-modules/` (a submodule shared with other firmwares),
  `components/product/` (contracts of this one), `docs/`, `platformio.ini`, `tools/`,
  `CMakeLists.txt`, `cmake/`. If you need a change there, do not make it:
  describe it precisely in your report and work around it locally.
- Component-specific ports (interfaces for I/O) live in the component that
  CONSUMES them (e.g. `IStore` in `settings`), header
  `include/e4m/<name>/ports.hpp`. `IClock` already exists in
  `e4m/ports.hpp`.
- Do not commit, push, or run state-changing git commands.

## Structure (see `spec/architecture.md`, `spec/toolchain.md`)
- Pure code in `core/` (+ public headers in `include/e4m/<name>/`), namespace
  `e4m::<name>` (or `e4m` for shared vocabulary). No ESP-IDF, FreeRTOS or
  Arduino includes in `core/` or `include/`. IDF glue only in `src/` and only
  if your brief says so.
- Match the existing pattern in `components/cn105` (library.json, CMakeLists).
  New `.cpp` files in `core/` are picked up automatically by both builds.
- C++17, no exceptions, no RTTI, `-Wall -Wextra -Werror`. Prefer
  `std::array`, `std::string_view`, `std::optional`, `enum class`; fixed
  capacity buffers; no heap allocation in hot paths; no `std::iostream`.
  Plain `std::string`/`std::vector` are acceptable only off hot paths and only
  if bounded.
- Time only through `IClock`. No `sleep`, no real clocks, no sockets or files
  in `core/`.

## Test first
- Follow `/tdd`: write the failing test, then the code. Table-driven tests,
  every boundary (min-1, min, max, max+1), error paths, hostile input.
- Suites live in `test/test_<name>/test_<topic>.cpp` (Unity; each suite is its
  own binary with its own `main`). A test file must `#include` one header of
  every component it uses (LDF limitation, see `spec/toolchain.md`).
- Fakes you create go in `test/fakes/` with a name prefixed by your
  component, e.g. `test/fakes/hvac_fake_unit.hpp`.
- Tests are deterministic, order-independent and run in well under 10 s per
  suite.

## Building and running (parallel agents!)
Several agents work at the same time. To avoid corrupting each other's build
output, ALWAYS isolate your PlatformIO workspace:
```
export PATH=$HOME/.platformio/penv/bin:$PATH
export PLATFORMIO_WORKSPACE_DIR=$(git rev-parse --show-toplevel)/.pio-<yourname>
pio test -e native -f test_<name>
```
Run only native tests. Do NOT run firmware builds (`pio run`), `tools/check.sh`
or anything that touches the serial port or `sdkconfig.*`: the orchestrator
does that. Delete your `.pio-<yourname>` directory when you are done.

## Style
- Comments: at most 3 lines per block, at most 80 columns, only for
  non-obvious relations. Do not narrate obvious code. Public headers are
  documented by good names and types first.
- English only. No emojis.
- File header: none needed; the orchestrator adds the licence header later.

## Report format (<= 250 words)
1. Files created/changed (paths only).
2. Test command(s) run and results (counts).
3. Public API summary (names + one line each) that other components will use.
4. Deviations from the spec and why; ambiguities you resolved; conflicts.
5. Needed changes to shared contracts (exact proposal), if any.
6. Open problems.
