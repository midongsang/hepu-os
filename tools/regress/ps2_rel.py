#!/usr/bin/env python3
"""PS/2 鼠标相对移动 + 左键点击（纯 PS/2 回归专用）。

背景：qmp_click.py 发的是 abs 绝对轴事件，只有 usb-tablet 类设备接收；
i8042 PS/2 鼠标只吃 rel 相对位移。32 位内核鼠标从 (160,100) 起算
（见 kernel/arch/x86/mouse.c mouse_init），单次大位移会丢包，必须分段发。

用法:
  ps2_rel.py <qmp_sock> <x> <y> <screen_w> <screen_h> [move|click]

坐标为屏幕像素；本脚本在内部维护一个假定光标位置（160,100），把目标
坐标换算成分段相对位移。命中判定由桌面侧按真实鼠标坐标完成，本脚本不
改任何状态变量、不直接调渲染函数。
"""
import json
import socket
import sys
import time

# 与 kernel/arch/x86/mouse.c mouse_init 的初始坐标保持一致
START_X, START_Y = 160, 100
CHUNK = 14          # 每段最大位移（PS/2 单包 dx/dy 为 int8，留足余量）
STEP_DELAY = 0.08


class Qmp:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.s.settimeout(3)
        self._read()
        self._cmd({"execute": "qmp_capabilities"})

    def _read(self):
        buf = b""
        while True:
            try:
                chunk = self.s.recv(4096)
            except socket.timeout:
                return None
            if not chunk:
                return None
            buf += chunk
            for line in buf.split(b"\r\n"):
                if not line.strip():
                    continue
                try:
                    return json.loads(line)
                except json.JSONDecodeError:
                    continue

    def _cmd(self, obj):
        self.s.sendall((json.dumps(obj) + "\r\n").encode())
        for _ in range(8):
            r = self._read()
            if r is not None and ("return" in r or "error" in r):
                return r
        return None

    def rel(self, dx, dy):
        evs = []
        if dx:
            evs.append({"type": "rel", "data": {"axis": "x", "value": int(dx)}})
        if dy:
            evs.append({"type": "rel", "data": {"axis": "y", "value": int(dy)}})
        if evs:
            self._cmd({"execute": "input-send-event", "arguments": {"events": evs}})

    def button(self, down, button="left"):
        self._cmd({"execute": "input-send-event", "arguments": {"events": [
            {"type": "btn", "data": {"down": down, "button": button}}]}})

    def close(self):
        try:
            self.s.close()
        except Exception:
            pass


def main():
    sock, x, y, sw, sh = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), \
        int(sys.argv[4]), int(sys.argv[5])
    mode = sys.argv[6] if len(sys.argv) > 6 else "click"

    x = max(0, min(sw - 1, x))
    y = max(0, min(sh - 1, y))

    q = Qmp(sock)
    cx, cy = START_X, START_Y

    # 分段逼近目标，每段不超过 CHUNK；逐段发送后更新假定坐标。
    while True:
        dx, dy = x - cx, y - cy
        if dx == 0 and dy == 0:
            break
        sx = 0 if dx == 0 else (CHUNK if dx > 0 else -CHUNK)
        sy = 0 if dy == 0 else (CHUNK if dy > 0 else -CHUNK)
        if abs(dx) < abs(sx):
            sx = dx
        if abs(dy) < abs(sy):
            sy = dy
        q.rel(sx, sy)
        cx += sx
        cy += sy
        time.sleep(STEP_DELAY)

    if mode in ("click", "right"):
        button = "right" if mode == "right" else "left"
        q.button(True, button)
        time.sleep(0.25)
        q.button(False, button)
        time.sleep(0.25)

    q.close()
    print("ps2 %s (%d,%d) from (%d,%d)" % (mode, x, y, START_X, START_Y))


if __name__ == "__main__":
    main()
