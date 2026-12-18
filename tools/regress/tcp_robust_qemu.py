#!/usr/bin/env python3
"""P0-3 TCP 健壮性门禁：真实 e1000 + 可注入以太网模拟器。

启动宿主机 tcp_robust_sim.py（模拟 DHCP/ARP/10.0.2.3 多端口 TCP 对端，注入
丢包、乱序、坏校验和、错序/有效 RST、ICMP unreachable、半关闭等），QEMU 以
`-netdev socket` + e1000 接入，shell 里执行 /bin/tcp_robust_test64.elf。
串口输出要求 `[TCPROBUST] RESULT: PASS`，模拟器日志要求全部注入场景的判定
token（RTO 退避、快速重传、Nagle、TCP_NODELAY、延迟 ACK 等）。

用法：python3 tools/regress/tcp_robust_qemu.py <img> <workdir>
"""
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from gate64 import Serial, short_sock, PROMPT, QEMU, DATADIR  # noqa: E402

SIM = os.path.join(HERE, "tcp_robust_sim.py")
SIM_TOKENS = [
    "RTO_BACKOFF_OK",
    "FAST_RETX_OK",
    "7002 PAYLOAD_OK",
    "7003 SENT_OOO_AND_BAD_CSUM",
    "7003 SENT_REAL_SEG2",
    "7004 WRONG_RST_SENT",
    "7004 ALIVE_AFTER_WRONG_RST",
    "7005 VALID_RST_SENT",
    "HALF_CLOSE_FIN=1",
    "ICMP_SENT",
    "NAGLE_OK",
    "NODELAY_OK",
    "DACK_DELAYED_OK",
    "UDP_ICMP_SENT",
]


def main():
    if len(sys.argv) < 3:
        print("usage: tcp_robust_qemu.py <img> <workdir>")
        return 2
    img, workdir = sys.argv[1], sys.argv[2]
    os.makedirs(workdir, exist_ok=True)
    port = 18123 + (os.getpid() % 500)
    sim_log_path = os.path.join(workdir, "sim.log")
    sim_log = open(sim_log_path, "wb")
    sim = subprocess.Popen([sys.executable, SIM, str(port), "110"],
                           stdout=sim_log, stderr=subprocess.STDOUT)

    def sim_text():
        try:
            return open(sim_log_path, "r", errors="replace").read()
        except OSError:
            return ""

    t0 = time.time()
    while time.time() - t0 < 4:
        if "LISTENING" in sim_text():
            break
        time.sleep(0.05)
    sockpath = short_sock("trser")
    monpath = short_sock("trmon")
    qlog = open(os.path.join(workdir, "qemu.log"), "wb")
    cmd = [QEMU]
    if DATADIR:
        cmd += ["-L", DATADIR]
    mac = "52:54:00:12:34:56"
    cmd += [
        "-rtc", "base=localtime",
        "-drive", "format=raw,file=%s,file.locking=off,snapshot=on" % img,
        "-m", "1024",
        "-smp", "1",
        "-display", "none",
        "-vga", "std",
        "-monitor", "unix:%s,server=on,wait=off" % monpath,
        "-serial", "unix:%s,server=on,wait=on" % sockpath,
        "-netdev", "socket,id=n1,connect=127.0.0.1:%d" % port,
        "-device", "e1000,netdev=n1,mac=%s" % mac,
    ]
    proc = subprocess.Popen(cmd, stdout=qlog, stderr=qlog, env=os.environ.copy())
    serial = None
    rc = 1
    try:
        serial = Serial(sockpath)
        deadline = time.time() + 35
        entered = False
        while time.time() < deadline:
            serial.send("\r")
            time.sleep(0.08)
            if "[INIT] serial shell (pre-desktop) entered" in serial.text:
                entered = True
                break
        if not entered or not serial.wait_for(PROMPT, 5):
            print("TCPROBUST-GATE: FAIL shell not entered")
            print(serial.text[-3000:])
            return 1
        # 泵 shell 主循环让 DHCP 完成（每次回车驱动一轮 net64_poll/dhcp64_poll）
        deadline = time.time() + 12
        while time.time() < deadline:
            serial.send("\r")
            time.sleep(0.08)
            if "DHCP_BOUND" in sim_text():
                break
        time.sleep(0.3)
        serial.drain(quiet=0.4)
        if "DHCP_BOUND" not in sim_text():
            print("TCPROBUST-GATE: FAIL DHCP not bound")
            print("--- sim ---")
            print(sim_text()[-2000:])
            return 1
        mark = serial.mark()
        serial.send(" exec /bin/tcp_robust_test64.elf\r")
        deadline = time.time() + 55
        body = ""
        while time.time() < deadline:
            body = serial.since(mark)
            if "[TCPROBUST] RESULT:" in body and PROMPT in body[body.rfind("[TCPROBUST] RESULT:"):]:
                break
            time.sleep(0.1)
        print("---- serial (probe) ----")
        print(body)
        time.sleep(0.8)
        stxt = sim_text()
        print("---- simulator log ----")
        print(stxt)
        probe_ok = "[TCPROBUST] RESULT: PASS" in body
        missing = [t for t in SIM_TOKENS if t not in stxt]
        ok = probe_ok and not missing
        print("probe_pass=%s missing_sim_tokens=%s" % (probe_ok, missing))
        print("TCPROBUST-GATE: %s" % ("PASS" if ok else "FAIL"))
        rc = 0 if ok else 1
        return rc
    finally:
        if serial is not None:
            try:
                serial.close()
            except Exception:
                pass
        try:
            proc.kill()
            proc.wait(timeout=3)
        except Exception:
            pass
        try:
            sim.kill()
            sim.wait(timeout=3)
        except Exception:
            pass
        sim_log.close()
        qlog.close()


if __name__ == "__main__":
    sys.exit(main())
