# Klest

_A lean Wayland desktop environment in C, built to adapt and thriving through simplicity._

[![Release](https://img.shields.io/github/v/release/ElenaFri/klest-desktop?include_prereleases)](https://github.com/ElenaFri/klest-desktop/releases)
[![CI](https://github.com/ElenaFri/klest-desktop/actions/workflows/ci.yml/badge.svg)](https://github.com/ElenaFri/klest-desktop/actions/workflows/ci.yml)
[![Coverage](https://codecov.io/gh/ElenaFri/klest-desktop/branch/main/graph/badge.svg)](https://codecov.io/gh/ElenaFri/klest-desktop)
[![Open in Codespaces](https://img.shields.io/badge/demo-Codespaces-2ea44f?logo=githubcodespaces)](https://codespaces.new/ElenaFri/klest-desktop)

<img src="logo.png" alt="Klest's logo" width="200">

> "Winter is coming, and we know what's coming with it."

Klest takes its name from the crossbill, a bird adapted to hard winters. Its distinctive beak is not a decoration, but a practical answer to the conditions in which it lives.

The same idea guides this project: a desktop environment should adapt to its user, not the other way around. Klest aims to be lightweight and straightforward to configure, with sensible defaults for those who want things to work and enough flexibility for those who want to shape their own environment.

Built in C and designed around Wayland, Klest follows a modular approach: small, independent components, clear interfaces, and the freedom to replace or extend parts without rebuilding everything around them.

Minimalism, here, is not about removing features for the sake of it. It is about keeping what matters, making it understandable, and leaving room for the user to decide what comes next.

## Try the live demo

No Linux machine at hand? Run a complete Klest session in your browser, on a disposable GitHub Codespace:

[![Open in Codespaces](https://img.shields.io/badge/Open%20in-Codespaces-2ea44f?logo=githubcodespaces)](https://codespaces.new/ElenaFri/klest-desktop)

1. Click the badge — a GitHub account is required, and the session uses your free Codespaces quota.
2. GitHub opens a **Set up your codespace** page. Keep the defaults and press the green **Create codespace** button (do not click the repository name, that just navigates back to the repository).
3. Wait a few minutes while the image builds and Klest starts; the demo tab then opens by itself.
4. Press **Connect** in the noVNC page: the Klest session, streamed live.

Once inside, try:

- `Alt+Return` — open a foot terminal
- `Alt+Space` — open the launcher, type to filter, `Enter` to launch
- `Alt+1`..`4` — switch workspaces
- the panel: click a workspace indicator, or a window in the list
- `Alt+Escape` — quit the session

The Codespace sleeps when idle and costs nothing while stopped; delete it when you are done.

<details>
<summary>The demo tab shows <code>HTTP ERROR 401</code></summary>

A privately forwarded port requires an authentication cookie that some browsers block. Two ways out:

1. Reload the tab once — if the codespace session cookie was simply not ready yet, the page now loads.
2. In the codespace, open the **PORTS** panel, right-click the `6080` entry, choose **Port Visibility → Public**, then reload the demo tab. A public port needs no login — and newly created codespaces set this automatically.

</details>

> Klest is in early development.

## Technical stack

- **Language:** C (C17)
- **Display protocol:** Wayland
- **X11 compatibility:** XWayland — legacy X11 applications run next to Wayland-native ones, with interactive move/resize and window controls
- **Initial target:** Debian
- **Compositor:** wlroots
- **GUI tools:** GTK
- **Build system:** Meson + Ninja
- **Configuration:** TOML
- **Component interface:** Wayland protocols (layer-shell); Unix sockets only if needed

The reasoning behind each choice, as well as the questions still open, are documented in the [Architecture Decision Records](docs/adr/README.md).

For build, test and install instructions, see [INSTALL.md](INSTALL.md).
