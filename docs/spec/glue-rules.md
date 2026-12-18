# Rules for ESP-IDF glue agents (wave 2)

Read `agent-rules.md` first (clean room, style, no commits, report format).
This file overrides it where it differs: glue agents write `src/`, run
firmware builds, and work in a PRIVATE COPY of the tree.

## What glue is
Thin adapters that implement the ports of finished, tested cores with ESP-IDF
(IDF 5.5.3, PlatformIO `espressif32@6.13.0`) and connect them to the event bus
(`e4m/bus.hpp`). Logic does not belong here. If you find yourself writing
decisions, parsing, state machines or formatting, it belongs in the pure `core/`
with a native test: add it there (new files only, plus a new test suite
`test/test_<component>_glue_<topic>/`) and say so in your report.
Never change existing core behaviour or its tests; report problems instead.

## Private copy workflow (mandatory)
Several glue agents work at the same time and firmware builds share generated
files (`sdkconfig.<env>`, `.pio*`). Therefore:
```
REPO=$(git rev-parse --show-toplevel)
WORK=$REPO-w-<yourname>
rsync -a --exclude .git --exclude '.pio*' --include 'sdkconfig.defaults' \
  --exclude 'sdkconfig.*' $REPO/ $WORK/
cd $WORK && export PATH=$HOME/.platformio/penv/bin:$PATH
pio run -e atoms3-env4      # also atoms3-nobsec and atoms3 (BSEC2) when relevant
pio test -e native          # all host suites must stay green
```
(`vendor/` and `managed_components/` are copied, so no re-download is needed.)
Work and build ONLY in `$WORK`. When your work is done and green there, sync
back exactly your owned paths:
```
rsync -a $WORK/components/<owned>/ $REPO/components/<owned>/   # per owned dir
rsync -a $WORK/test/<owned suites>/ $REPO/test/<owned suites>/
```
Do not sync anything else (no `main/`, no `docs/`, no `sdkconfig.defaults`,
no other component, no `platformio.ini`, no `tools/`). Then run
`cd $REPO && git status --short` and confirm only your paths changed. Delete
`$WORK` at the end.

## Ownership
Each brief lists your OWNED paths. You may edit the `CMakeLists.txt` and
`idf_component.yml` of your owned components (REQUIRES, PRIV_REQUIRES, managed
components). You may NOT edit the shared modules (`e4x-modules/`, a submodule) or
the contracts of this firmware (`components/product`),
`sdkconfig.defaults`, `platformio.ini`, `cmake/`, `main/`, `tools/`, `docs/`.
If you need an sdkconfig option, add it to `sdkconfig.defaults` IN YOUR COPY to
test, and list the exact lines in your report; the orchestrator merges them.

## Hardware
Do NOT flash or open the serial port in this wave (a later integration agent
does). Compile and link for the three firmware envs only.

## Concurrency rules
- Cores are single-owner and not thread-safe. Serialise access with a mutex or
  funnel everything through ONE task; document the owner of each core object.
- Event handlers on the app loop must return in < 1 ms: record state, signal
  the owning task, return. Slow work (Wi-Fi scan result processing, NVS writes,
  OTA flash writes, JSON rendering for big payloads) runs on its owner task.
- No `delay()`/busy loops; wait on queues, event groups, `esp_timer`. Never
  block the app event loop, the Wi-Fi/lwIP callbacks or the httpd task for
  more than a few ms except inside an explicit worker.
- Task creation: use stack sizes and priorities from
  `components/board/include/e4m/product_rtos.hpp` (add constants there ONLY in your
  copy and list them in the report).
- Check every IDF return code; log failures with `ESP_LOGE` (never secrets).
- No heap allocation in steady-state loops; allocate at start-up.

## Public glue API
Each glue component exposes ONE start function in
`components/<name>/include/e4m/<name>/start.hpp` using only e4m types and
plain pointers (no IDF types in the header), e.g. `bool start(const Deps&)`.
`main/` (written later by the orchestrator) only calls these.

## Report additions
Add to the report: start-function signature(s) and the Deps each needs, which
task owns which core object, events subscribed/posted, sdkconfig lines needed,
IDF/managed component dependencies added, image size delta per env, and the
verification you could do without hardware.
