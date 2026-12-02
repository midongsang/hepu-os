#!/usr/bin/env python3
"""HTTPS shell 端到端复测：启动 e1000 QEMU，进 pre-desktop shell 后执行
`https https://10.0.2.2:4433/`。运行前先在宿主启动 tools/tls12_e2e.sh
生成的 `openssl s_server`（4433），脚本只负责 guest 侧。

用法：
  python3 tools/regress/https_shell_test.py <image> <serial-out>
"""
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "regress"))
import gate64

TC = ROOT.parent / ".toolchain" / "pkg" / "root2"
QEMU = os.environ.get("QEMU64", str(TC / "usr/bin/qemu-system-x86_64"))
DATADIR = os.environ.get(
    "QEMU_DATADIR", str(ROOT.parent / ".toolchain/pkg/datadir")
)
MODULE_DIR = os.environ.get(
    "QEMU_MODULE_DIR", str(TC / "usr/lib/x86_64-linux-gnu/qemu")
)
LIBDIR = f"{TC}/usr/lib/x86_64-linux-gnu:{TC}/lib/x86_64-linux-gnu"


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__.strip())
        return 2
    image, out = sys.argv[1], sys.argv[2]
    work = tempfile.mkdtemp(prefix="https_shell_")
    sock = os.path.join(work, "serial.sock")
    qlog = open(os.path.join(work, "qemu.log"), "wb")
    env = os.environ.copy()
    env["QEMU_MODULE_DIR"] = MODULE_DIR
    env["LD_LIBRARY_PATH"] = LIBDIR + env.get("LD_LIBRARY_PATH", "")
    cmd = [
        QEMU,
        "-L", DATADIR,
        "-rtc", "base=localtime",
        "-drive", f"format=raw,file={image},file.locking=off,snapshot=on",
        "-m", "1024",
        "-smp", "1",
        "-display", "none",
        "-vga", "std",
        "-serial", f"unix:{sock},server=on,wait=on",
        "-nic", "user,model=e1000",
    ]
    proc = subprocess.Popen(cmd, stdout=qlog, stderr=qlog, env=env)
    serial = gate64.Serial(sock)
    body = ""
    try:
        deadline = time.time() + 100
        while time.time() < deadline:
            serial.send("\r")
            time.sleep(0.08)
            if "[INIT] serial shell (pre-desktop) entered" in serial.text:
                break
        else:
            print("HTTPS-SHELL: FAIL: shell not entered")
            return 1
        serial.wait_for(gate64.PROMPT, 5)
        serial.drain(quiet=0.5)
        mark = serial.mark()
        serial.send(" https https://10.0.2.2:4433/\r")
        end = time.time() + 40
        while time.time() < end:
            body = serial.since(mark)
            echo = body.rfind("https https://")
            if echo >= 0 and body.find(gate64.PROMPT, echo + 20) >= 0:
                break
            time.sleep(0.05)
        print(body)
        if "https: HTTP 200," not in body:
            print("HTTPS-SHELL: FAIL")
            return 1
        print("HTTPS-SHELL: PASS")
        return 0
    finally:
        Path(out).parent.mkdir(parents=True, exist_ok=True)
        Path(out).write_text(serial.text, errors="replace")
        serial.close()
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        qlog.close()


if __name__ == "__main__":
    raise SystemExit(main())
