# Changelog

## Unreleased

### Added

- Interactive live demo on GitHub Codespaces: one click from the README runs a
  complete Klest session in the browser (wlroots x11 backend on Xvfb, streamed
  over noVNC).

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
