# Klest live-demo devcontainer.
#
# A self-contained Debian trixie image that can build Klest and run a complete
# interactive session with no GPU: Klest renders through the wlroots x11
# backend onto a virtual X display (Xvfb), which is then streamed to the
# browser over VNC (x11vnc + noVNC). Used by the GitHub Codespaces demo linked
# from the README.

FROM debian:trixie

ARG DEBIAN_FRONTEND=noninteractive

# Klest build requirements (same set as CI; see .github/workflows/ci.yml),
# plus the demo plumbing: session D-Bus (klest-notify), a Wayland terminal
# (foot), notify-send for the notification demo, and the X/VNC stack.
# sudo is required by GitHub Codespaces for non-root remote users.
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    ca-certificates \
    curl \
    dbus-daemon \
    dbus-x11 \
    foot \
    gh \
    git \
    libgtk-4-dev \
    libnotify-bin \
    libsystemd-dev \
    libwayland-bin \
    libwayland-dev \
    libwlroots-0.18-dev \
    libxkbcommon-dev \
    meson \
    ninja-build \
    novnc \
    pkg-config \
    procps \
    sudo \
    wayland-protocols \
    websockify \
    x11vnc \
    xvfb \
    && rm -rf /var/lib/apt/lists/*

# noVNC's client page lives at vnc.html; a bare visit to the forwarded port
# should land on it instead of a 404. Done at build time: the unprivileged
# runtime user cannot write to /usr/share.
RUN ln -sf vnc.html /usr/share/novnc/index.html

# Everything the demo needs runs unprivileged: Xvfb, Klest and the VNC/web
# bridge only touch the user's home and /tmp. Codespaces requires sudo for its
# tooling, hence the passwordless entry.
RUN useradd -m -s /bin/bash klest \
    && echo 'klest ALL=(ALL) NOPASSWD:ALL' > /etc/sudoers.d/klest \
    && chmod 0440 /etc/sudoers.d/klest
USER klest
