#!/usr/bin/env python3
"""QMP send-key 批量输入（只用于测试夹具的 ASCII/数字键）。

用法:
  qmp_type.py <qmp_sock> <text> [chunk] [delay]

QEMU 6.2 的 send-key 每个键是 KeyValue 对象，不能直接传字符串。按 chunk
分批发送，避免一次塞满内核键盘队列；只支持小写字母、数字、ret、spc。
"""
import json
import socket
import sys
import time

KEY_ALIAS = {" ": "spc", "\n": "ret"}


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

    def close(self):
        try:
            self.s.close()
        except Exception:
            pass


def main():
    sock, text = sys.argv[1], sys.argv[2]
    chunk = int(sys.argv[3]) if len(sys.argv) > 3 else 10
    delay = float(sys.argv[4]) if len(sys.argv) > 4 else 0.12
    q = Qmp(sock)
    for i in range(0, len(text), chunk):
        part = text[i:i + chunk]
        keys = [{"type": "qcode", "data": KEY_ALIAS.get(ch, ch)} for ch in part]
        r = q._cmd({"execute": "send-key", "arguments": {"keys": keys}})
        if r and "error" in r:
            print("send-key error:", r)
            q.close()
            sys.exit(4)
        time.sleep(delay)
    q.close()
    print("qmp type %d chars" % len(text))


if __name__ == "__main__":
    main()
