# Klest 0.2.0 — XWayland release

X11 applications now run transparently next to Wayland-native clients, and the
settings tool covers the whole configuration surface.

## Added

- **XWayland support.** X11 windows map, focus, move, resize, minimize and
  maximize through the same controls as Wayland windows. Transient dialogs are
  managed as regular windows, override-redirect surfaces (menus, tooltips)
  render above windows without entering the workspace bookkeeping, and the
  EWMH/ICCCM hints (`_NET_WM_STATE`, `WM_STATE`, `WM_NAME`,
  `WM_TRANSIENT_FOR`) stay in sync. Title-bar drags work: `_NET_WM_MOVERESIZE`
  starts the same interactive move/resize grabs as the XDG shell, and the WM
  mediates every configure.
- **XWayland session fallback.** If Xwayland dies before becoming ready, Klest
  starts the session without X11 after a readiness timeout
  (`KLEST_XWAYLAND_TIMEOUT_MS`, default 5 s) instead of waiting forever.
- **Complete `klest-settings`.** The wallpaper image (with a file picker) and
  the XKB keyboard layout, variant, model and options join the existing
  settings.
- **Configurable keybindings.** The Alt-modified shortcuts (quit, terminal,
  launcher, minimize, maximize, cycle focus) can be redefined or disabled under
  `[keybindings]`, as xkb keysym names; SIGHUP reload applies changes without a
  restart.
- **Screenshots.** Klest implements `wlr-screencopy-unstable-v1`, so capture
  tools such as `grim` work out of the box.

## Fixed

- Codespaces demo: documented the real failure modes — making the forwarded
  port public (HTTP 401 workaround) and restarting the session with
  `scripts/codespaces-demo.sh`, which is idempotent.

## Validation

- 18 unit and headless integration tests, including an X11/Wayland
  cross-protocol scenario (window lifecycle, workspaces, minimize/maximize,
  interactive move and resize, dialogs and override-redirect surfaces)
- AddressSanitizer and UndefinedBehaviorSanitizer test runs
- Repeated full-suite and back-to-back stress runs of the XWayland scenario

## Known limitations

- Fullscreen requests are acknowledged but not yet implemented.
- The interactive grabs follow the pointer; keyboard-driven move/resize is not
  available.

## Install

See [INSTALL.md](https://github.com/ElenaFri/klest-desktop/blob/main/INSTALL.md)
for Debian packages, or try the live demo in a Codespace from the
[README](https://github.com/ElenaFri/klest-desktop#readme).
