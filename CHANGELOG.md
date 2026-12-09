# Changelog

## 0.2.0

XWayland release: X11 applications now run transparently next to Wayland-native
clients, and the settings tool covers the whole configuration surface.

### Added

- XWayland support: X11 windows map, focus, move, resize, minimize and maximize
  through the same controls as Wayland windows. Transient dialogs are managed
  as regular windows, override-redirect surfaces (menus, tooltips) render
  above windows without entering the workspace bookkeeping, and the EWMH/ICCCM
  hints (`_NET_WM_STATE`, `WM_STATE`, `WM_NAME`, `WM_TRANSIENT_FOR`) stay in
  sync. Title-bar drags work: `_NET_WM_MOVERESIZE` starts the same interactive
  move/resize grabs as the XDG shell, and the WM mediates every configure.
- XWayland session fallback: if Xwayland dies before becoming ready, Klest
  starts the session without X11 after a readiness timeout
  (`KLEST_XWAYLAND_TIMEOUT_MS`, default 5 s) instead of waiting forever.
- `klest-settings` now covers the full configuration surface: the wallpaper
  image (with a file picker) and the XKB keyboard layout, variant, model and
  options join the existing settings.
- Configurable keybindings: the Alt-modified shortcuts (quit, terminal,
  launcher, minimize, maximize, cycle focus) can be redefined or disabled
  under `[keybindings]` (`quit_key`, `terminal_key`, `launcher_key`,
  `minimize_key`, `maximize_key`, `cycle_focus_key`), as xkb keysym names.
  The built-in defaults keep the documented shortcuts; SIGHUP reload applies
  changes without a restart.
- Screenshots: Klest implements `wlr-screencopy-unstable-v1`, so capture tools
  such as `grim` work out of the box.

### Fixed

- Codespaces demo: documented the real failure modes — making the forwarded
  port public (HTTP 401 workaround) and restarting the session with
  `scripts/codespaces-demo.sh`, which is idempotent.

### Validation

- 18 unit and headless integration tests, including an X11/wayland
  cross-protocol scenario (window lifecycle, workspaces, minimize/maximize,
  interactive move and resize, dialogs and override-redirect surfaces)
- AddressSanitizer and UndefinedBehaviorSanitizer test runs
- Repeated full-suite and back-to-back stress runs of the XWayland scenario

### Known limitations

- Fullscreen requests are acknowledged but not yet implemented.
- The interactive grabs follow the pointer; keyboard-driven move/resize is not
  available.

## 0.1.0

First stable release of the Klest desktop environment for Debian.

### Added

- Manual pages for every component (`klest`, `klest-session`,
  `klest-background`, `klest-panel`, `klest-launcher`, `klest-notify`,
  `klest-settings`); the packages now pass `lintian` with no warnings.
- Interactive live demo on GitHub Codespaces: one click from the README runs a
  complete Klest session in the browser (wlroots x11 backend on Xvfb, streamed
  over noVNC).

### Validation

- 17 unit and headless integration tests
- AddressSanitizer and UndefinedBehaviorSanitizer test runs
- Debian QEMU VM: fresh install, upgrade from `0.1.0~beta-1`, uninstall/purge
- Configuration robustness: invalid TOML, missing or corrupt wallpaper
- Repeated start/stop cycles and `SIGHUP` reload stress tests
- Real Wayland clients (`foot`) and D-Bus notifications
- `lintian`-clean packaging

### Known limitations

Klest currently supports Wayland-native clients only; XWayland support is
planned for `0.2.0`.

## 0.1.0-beta

Daily-drivable preview for Debian.

### Added

- `klest-background` now loads a PNG wallpaper (`[appearance].background_image`),
  scaled to cover each output, with the solid `background_color` as a fallback
  and as the backdrop for any transparency.
- Configurable keyboard layout via `[keyboard]` (`layout`, `variant`, `model`,
  `options`), mapped to xkb; empty fields keep the system default.
- Hot configuration reload on `SIGHUP`: the compositor re-applies keyboard
  settings in place, and `klest-background` reloads its wallpaper, with no
  session restart.

### Still deferred

- XWayland support (planned for `0.2.0`).

## 0.1.0-alpha.1

First installable preview of Klest for Debian.

### Included

- wlroots-based Wayland compositor with keyboard, pointer and layer-shell support
- Workspaces, window focus, move, minimize and maximize controls
- Background, panel, application launcher and notification components
- TOML configuration and optional GTK settings tool
- Debian packages, Wayland session entry and QEMU VM test workflow

### Validation

- 17 unit and headless integration tests
- AddressSanitizer and UndefinedBehaviorSanitizer test runs
- Debian package install and headless smoke test in Debian QEMU
- CI and release validation checks

### Known limitations

This is an early preview. Klest currently supports Wayland-native clients only
(no XWayland); XWayland remains planned for `0.2.0`.
