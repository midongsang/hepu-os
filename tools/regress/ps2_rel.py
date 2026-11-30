#!/usr/bin/env python3
"""PS/2 鼠标相对移动 + 左键点击（纯 PS/2 回归专用）。

背景：qmp_click.py 发的是 abs 绝对轴事件，只有 usb-tablet 类设备接收；
i8042 PS/2 鼠标只吃 rel 相对位移。32 位内核鼠标从 (160,100) 起算
（见 kernel/arch/x86/mouse.c mouse_init），单次大位移会丢包，必须分段发。

用法:
  ps2_rel.py <qmp_sock> <x> <y> <last_x> <last_y> [move|click]

调用方维护上一次假定光标位置 (last_x, last_y)，本次按差值走相对位移；
命中判定由桌面侧按真实鼠标坐标完成，本脚本不改任何状态变量、不直接调
渲染函数。
"""
import json
import socket
import sys
import time

CHUNK = 16          # 每段最大位移（PS/2 单包 dx/dy 为 int8，留足余量）
STEP_DELAY = 0.04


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

    def rel(self, axis, delta):
        step = CHUNK
        while delta != 0:
            d = max(-step, min(step, delta))
            self._cmd({"execute": "input-send-event", "arguments": {"events": [
                {"type": "rel", "data": {"axis": axis, "value": d}}]}})
            delta -= d
            time.sleep(STEP_DELAY)

    def button(self, down, button="left"):
        self._cmd({"execute": "input-send-event", "arguments": {"events": [
            {"type": "btn", "data": {"down": down, "button": button}}]}})

    def close(self):
        try:
            self.s.close()
        except Exception:
            pass


def main():
    sock, x, y, lx, ly = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), \
        int(sys.argv[4]), int(sys.argv[5])
    mode = sys.argv[6] if len(sys.argv) > 6 else "click"

    q = Qmp(sock)
    q.rel("x", x - lx)
    q.rel("y", y - ly)
    time.sleep(0.3)

    if mode in ("click", "right"):
        button = "right" if mode == "right" else "left"
        q.button(True, button)
        time.sleep(0.25)
        q.button(False, button)
        time.sleep(0.25)

    q.close()
    print("ps2 click (%d,%d) assumed now at (%d,%d)" % (x, y, x, y))


if __name__ == "__main__":
    main()
