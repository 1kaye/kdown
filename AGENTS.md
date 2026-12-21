# AGENTS.md — kdown (`kbit` Wayland App)

`kdown` is a pure-C11, single-threaded (`Threads=1`), pure-black native Wayland download manager (`curl` + `yt-dlp`, smart folder routing, fail-closed Tor/proxy/DoH privacy, Firefox WebExtension) built on **kbit** (`mode1-canvas`, synced with `kbit 0.5.0`).

## Discovery & Documentation
- `kbit-info --json` — machine-readable manifest (limits, widgets, paths, constraints)
- `kbit-info --api` — complete widget, layout, systems, and testing API reference
- `kbit-info --invariants` — formal safety and performance invariants
- `kbit-info --doctor .` — project hygiene and invariant audit
- `pkg-config --variable=agent_doc kbit` — path to installed `AGENT.md`

## Architecture
- `src/ui.c`, `src/ui.h` — **Wayland-free** pure-black immediate-mode UI (`ui_draw`, Mode 1 canvas). Tested headlessly with zero Wayland headers or display server.
- `src/kdown.h`, `src/rules.c`, `src/config.c`, `src/dl.c`, `src/tor.c`, `src/ytdlp.c`, `src/ipc.c` — Wayland-free core state, routing rules, config, non-blocking `curl`/`yt-dlp`/`tor` process control, and single-instance / native-messaging IPC.
- `src/main.c` — thin Wayland + `kbit_loop_t` shell (`kbit_wl_create`, keyboard/pointer/scroll/DnD/IME callbacks, CSD handling, watched FDs, CLI and `--native-msg` entrypoints).
- `tests/test_kdown.c`, `tests/test_props.c` — deterministic unit, headless UI + layout-lint, and randomized property/fuzz tests.
- `extension/` — event-driven Firefox WebExtension (`manifest.json`, `background.js`, `content.js`, `popup.html`, `popup.js`, `install.sh`).

## Build, Test & Verify
```bash
make clean && make CFLAGS="-O3 -pipe -Werror"
make test && make test-asan      # unit + property/fuzz suites + ASan/UBSan
make proptest                    # randomized property/fuzz suite only
kbit-info --doctor .
kbit-verify . ./kdown
KBIT_INSPECT=1 ./kdown           # live Unix socket: INFO, TREE, LINT, CLICK, SNAP, QUIT
```

## Install & Firefox Extension
```bash
sudo make install                # installs /usr/local/bin/kdown, kdown-native-host, desktop/icon, /etc/kdown/config.toml
./extension/install.sh --user    # native messaging host manifest for current user
sudo ./extension/install.sh --system  # optional permanent system-wide Firefox AutoConfig install
```

## Non-Negotiable Invariants
1. **Pure C11, `Threads=1`**: never add `-pthread`/`-lpthread` or link OpenGL, EGL, Mesa, GTK, Qt, Cairo, Pango, GLib, ICU, C++, `libcurl`, `libssl`, or `libsystemd`.
2. **Dead-code stripping**: keep `-ffunction-sections -fdata-sections` and `-Wl,--gc-sections` in `Makefile`.
3. **Zero `malloc` per frame** inside `ui_draw()`, and **0 idle CPU ticks** over 500 ms idle.
4. **Headless isolation**: never include `<wayland-*.h>` or `<xkbcommon*.h>` in `src/` or `tests/`; use `KBIT_KEY_*` and ASCII keysyms from `kbit.h`.
5. **Clean layout**: every view (downloads, probing, media/file picker, rules & privacy) must pass `kbit_test_lint(ui, ...) == 0` and `!kbit_ui_overflowed(ui)` at 1x and 2x scale.
6. **Fail-closed privacy & zero-garbage cleanup**: never silently fall back to direct ISP traffic when Tor/proxy is unavailable, and always clean up `.kdown.part` and `.kdown-tmp-*` artifacts on cancel, error, or shutdown.
