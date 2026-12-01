#!/usr/bin/env python3
"""Minimal RFB (VNC) client: captures the screen, injects Alt+Return,
captures again, and reports whether a new window appeared.

Used to validate the Klest demo keybinding chain from the outside:
RFB -> x11vnc -> Xvfb -> wlroots x11 backend -> Klest -> foot.
"""

import socket
import struct
import sys
import time

HOST = "127.0.0.1"
PORT = 15900


def recv_exact(sock, n):
    data = b""
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            raise EOFError(f"connection closed after {len(data)}/{n} bytes")
        data += chunk
    return data


class RfbClient:
    def __init__(self, host, port):
        self.sock = socket.create_connection((host, port), timeout=15)
        self.handshake()
        self.read_server_init()

    def handshake(self):
        version = recv_exact(self.sock, 12)
        print(f"server version: {version.decode().strip()}")
        self.sock.sendall(b"RFB 003.008\n")
        n_types = recv_exact(self.sock, 1)[0]
        types = recv_exact(self.sock, n_types)
        print(f"security types offered: {list(types)}")
        if 1 not in types:  # 1 = None
            raise RuntimeError("no passwordless security type offered")
        self.sock.sendall(bytes([1]))
        result = struct.unpack(">I", recv_exact(self.sock, 4))[0]
        if result != 0:
            raise RuntimeError(f"security handshake failed: {result}")
        self.sock.sendall(bytes([1]))  # ClientInit: shared
        print("authenticated (security: none)")

    def read_server_init(self):
        header = recv_exact(self.sock, 24)
        self.width, self.height = struct.unpack(">HH", header[0:4])
        bpp = header[4]
        self.bpp = bpp // 8
        self.true_color = header[6]
        rmax, gmax, bmax = struct.unpack(">HHH", header[8:14])
        self.shifts = (header[14], header[15], header[16])
        self.maxes = (rmax, gmax, bmax)
        name_len = struct.unpack(">I", header[20:24])[0]
        name = recv_exact(self.sock, name_len).decode(errors="replace")
        print(f"server format: {bpp}bpp truecolor={self.true_color}")
        print(f"framebuffer {self.width}x{self.height} name={name!r}")
        # Force a truecolor RGB format so pixels decode predictably.
        fmt = struct.pack(">BBBBHHHBBB3x",
                          32, 24, 0, 1, 255, 255, 255, 16, 8, 0)
        self.sock.sendall(struct.pack(">B3x", 0) + fmt)  # SetPixelFormat (type + 3 pad + format)
        self.bpp = 4
        self.shifts = (16, 8, 0)
        self.maxes = (255, 255, 255)
        self.set_encodings()

    def set_encodings(self):
        self.sock.sendall(struct.pack(">BxH i", 2, 1, 0))  # raw encoding

    def request_frame(self):
        self.sock.sendall(struct.pack(">BBHHHH", 3, 0, 0, 0, self.width, self.height))
        msg_type = recv_exact(self.sock, 1)[0]
        if msg_type == 1:  # SetColourMapEntries — read and retry
            body = recv_exact(self.sock, 3)
            n_colors = struct.unpack(">H", body[1:3])[0]
            recv_exact(self.sock, n_colors * 6)
            return self.request_frame()
        if msg_type == 2:  # Bell — ignore and retry
            return self.request_frame()
        if msg_type == 3:  # ServerCutText — ignore and retry
            length = struct.unpack(">I", recv_exact(self.sock, 4))[0]
            recv_exact(self.sock, length)
            return self.request_frame()
        if msg_type != 0:
            raise RuntimeError(f"unexpected server message type {msg_type}")
        n_rects = struct.unpack(">H", recv_exact(self.sock, 2))[0]
        frame = bytearray(self.width * self.height * self.bpp)
        for _ in range(n_rects):
            x, y, w, h = struct.unpack(">HHHH", recv_exact(self.sock, 8))
            encoding = struct.unpack(">i", recv_exact(self.sock, 4))[0]
            if encoding != 0:
                raise RuntimeError(f"unsupported encoding {encoding}")
            pixels = recv_exact(self.sock, w * h * self.bpp)
            for row in range(h):
                src = row * w * self.bpp
                dst = ((y + row) * self.width + x) * self.bpp
                frame[dst:dst + w * self.bpp] = pixels[src:src + w * self.bpp]
        return bytes(frame)

    def key_event(self, keysym, down):
        self.sock.sendall(struct.pack(">BBxI", 4, 1 if down else 0, keysym))

    def chord(self, mod_keysym, key_keysym):
        self.key_event(mod_keysym, True)
        time.sleep(0.05)
        self.key_event(key_keysym, True)
        time.sleep(0.05)
        self.key_event(key_keysym, False)
        self.key_event(mod_keysym, False)

    def region_mean(self, frame, x0, y0, x1, y1, step=8):
        """Mean of the scaled channel values in a region, on a subsampled grid."""
        total = [0, 0, 0]
        count = 0
        for y in range(y0, y1, step):
            for x in range(x0, x1, step):
                off = (y * self.width + x) * self.bpp
                pixel = int.from_bytes(frame[off:off + self.bpp], "big")
                for i in range(3):
                    total[i] += (pixel >> self.shifts[i]) & self.maxes[i]
                count += 1
        return tuple(t / count for t in total)


def main():
    client = RfbClient(HOST, PORT)

    print("capturing frame 1 (before)...")
    before = client.request_frame()
    mean_before = client.region_mean(before, 100, 80, 1100, 620)
    print(f"region mean before: ({mean_before[0]:.1f}, {mean_before[1]:.1f}, {mean_before[2]:.1f})")

    print("injecting Alt+Return (spawn terminal)...")
    client.chord(0xFFE9, 0xFF0D)  # Alt_L + Return
    time.sleep(3)

    print("capturing frame 2 (after)...")
    after = client.request_frame()
    mean_after = client.region_mean(after, 100, 80, 1100, 620)
    print(f"region mean after:  ({mean_after[0]:.1f}, {mean_after[1]:.1f}, {mean_after[2]:.1f})")

    delta = sum(abs(a - b) for a, b in zip(mean_before, mean_after))
    print(f"channel delta: {delta:.1f}")
    if delta > 15:
        print("VERDICT: SCREEN CHANGED — a window appeared, the keybinding chain works")
        return 0
    print("VERDICT: no visible change — keybinding did not fire")
    return 1


if __name__ == "__main__":
    sys.exit(main())
