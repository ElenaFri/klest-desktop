# Klest — TODO

## Decisions to lock

- [x] Language: C (C17)
- [x] Display protocol: Wayland
- [x] Initial target: Debian
- [x] Compositor foundation: wlroots
- [x] GUI toolkit: GTK
- [x] Build system: Meson + Ninja
- [x] Configuration format: TOML (tomlc17, vendored — ADR 0007)
- [x] Inter-module communication: deferred — Wayland covers compositor ↔ component; Unix sockets only for a future Klest control channel (ADR 0008)

## Open questions to settle

- [x] wlroots scope: stay close (resolved in ADR 0004)
- [x] Module granularity: minimal compositor + standalone Wayland clients (ADR 0009)
- [x] Configuration contract: simple defaults + advanced overrides (ADR 0007)

## Project setup

- [x] Set up Meson + Ninja build skeleton
- [x] Configure strict warnings (`-Wall -Wextra`) and sanitizers (ASan/UBSan)
- [x] Set up CI (GitHub Actions: build + test)
- [x] Add unit test harness
- [x] Add compositor integration tests (headless startup and window lifecycle)
- [x] Document the Debian build/run requirements

## First installable preview — `0.1.0-alpha.1`

- [x] Build local Debian packages (`klest` core; GTK settings kept separate)
- [x] Add a Wayland session entry and first-run user configuration
- [x] Install and launch the packages in the Debian QEMU test VM
- [x] Install alpha packages in a fresh, minimal Debian VM overlay
- [x] Headless VM + SSH test helper (`scripts/vm-headless.sh`)
- [x] Boot that VM and verify the session and default components
- [x] Re-run Sonar and address release-blocking findings
- [x] Tag `v0.1.0-alpha.1` after the release checks

## First milestones

- [x] Minimal wlroots-based compositor that starts and shows an output
- [x] Handle keyboard and mouse input
- [x] Open, move, and close a window
- [x] Load configuration from a TOML file
- [x] First GTK configuration tool (`klest-settings`)

## 0.1.0-beta — daily-drivable preview

- [x] `klest-background`: load a wallpaper image (PNG), with solid-colour fallback
- [x] Keyboard layout configurable in TOML (`[keyboard]`, xkb options)
- [x] Hot config reload (SIGHUP)
- [x] Re-run Sonar and resolve or document remaining findings
- [x] Build/install the beta packages and run the VM smoke test
- [x] Tag `v0.1.0-beta`

## 0.1.0 — first stable release

- [x] Manual pages for every component; packaging passes `lintian`
- [x] Interactive live demo on GitHub Codespaces
- [x] VM release checks: fresh install, upgrade from beta, smoke test
- [x] Tag `v0.1.0`

## 0.2.0 — XWayland & configurability

- [x] M1: Configurable keybindings in TOML (`[keybindings]`, xkb keysym names;
      built-in defaults keep the documented shortcuts; empty disables)
- [x] M2: Screenshots (`wlr-screencopy-v1`, so `grim` works against Klest)
- [x] M3: XWayland support, in three verified steps:
  - [x] M3a: generalize the window model without changing existing XDG-shell behavior
  - [x] M3b: map, focus, title and configure XWayland toplevels; test with an X11 client
  - [x] M3c: verify workspace, minimize/maximize, popup and cleanup behavior for X11
- [x] XWayland startup fallback: wlroots 0.18 emits no public signal when
      Xwayland dies before becoming ready, so `run_configured_startup()`
      would wait forever; the session now starts without X11 after a
      ready-timeout in `klest_server_xwayland_start()` (tunable via
      `KLEST_XWAYLAND_TIMEOUT_MS`), covered by a `WLR_XWAYLAND`-based
      integration test
- [x] M4: `klest-settings` parity (wallpaper, keyboard layout) + release checks

## 0.3.0 — session & comfort (draft)

- [ ] Idle handling: screen blanking / DPMS off after a configurable delay
- [ ] Screen lock
- [ ] Per-output configuration (scale, transform)
- [ ] Interactive notification actions
- [ ] Panel clock format configuration

## Roadmap — components (ADR 0009)

The compositor stays minimal; every other part is a standalone Wayland client
that anchors to the screen through layer-shell.

- [x] Compositor: implement `wlr-layer-shell-unstable-v1` (+ headless test)
- [x] `klest-background` — standalone layer-shell client (solid colour or PNG wallpaper)
- [x] `klest-panel` — top bar with clock
- [x] Workspace model and controls in the compositor and panel (ADR 0010)
- [x] Window minimize/maximize (`Alt`+`F9`/`F10`) and a panel window list (click to focus, restore or minimize)
- [x] `klest-launcher` — application launcher
- [x] Notifications daemon (`klest-notify`, `org.freedesktop.Notifications` over D-Bus — ADR 0011)
- [x] Session startup: the compositor launches its components via `[startup] autostart` (ADR 0009)
- [ ] Klest control channel (Unix socket) — only if a real need appears (ADR 0008)
