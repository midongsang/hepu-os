#!/usr/bin/env python3
"""OPEN-06 residentd 文件请求/响应数据链路探针。

前置：镜像至少含 P2(/cfg) 与 P3(/data)；首次启动内核会自动 mkfs。
场景：
  1. late boot 自动拉起 residentd，出现 `[RESIDENT] data link ready`；
  2. shell `write /data/resident.in ping` -> daemon 写 `/data/resident.out`
     为 `pong tick=N`；
  3. status / events / echo: 均能得到响应，且请求文件被删除；
  4. `/data/residentd.log` 记录 start、heartbeat 与 req；
  5. 同 boot stop/start 后数据链路仍工作；
  6. reset 后 `/data` 日志保留，residentd 仍自动拉起且可再次 ping。
"""
import argparse
import os
import re
import socket
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gate64 import PROMPT, Serial, boot_common, Hmp  # noqa: E402


def wait_prompt(serial, mark, timeout=15.0):
    end = time.time() + timeout
    while time.time() < end:
        body = serial.since(mark)
        if PROMPT in body:
            return body
        time.sleep(0.05)
    return None


def send_cmd(serial, cmd, timeout=15.0):
    m = serial.mark()
    serial.send(" " + cmd + "\r")
    return wait_prompt(serial, m, timeout)


def wait_for(serial, cmd, needle, timeout=15.0):
    end = time.time() + timeout
    last = None
    while time.time() < end:
        last = send_cmd(serial, cmd)
        if last is not None and needle in last:
            return last
        time.sleep(0.4)
    return last


def wait_shell(serial, timeout=45, mark=None):
    start = serial.mark() if mark is None else mark
    deadline = time.time() + timeout
    while time.time() < deadline:
        serial.send("\r")
        time.sleep(0.08)
        if "[INIT] serial shell (pre-desktop) entered" in serial.since(start):
            if serial.wait_for(PROMPT, 5, mark=start):
                serial.drain(quiet=0.5)
                return True
    return False


def service_resident_healthy(out):
    return bool(out) and bool(re.search(r"residentd\s+active\s+healthy", out))


def wait_resident_ping(serial, timeout=15.0):
    """用实际 ping 响应判断新实例数据链路就绪。

    串口上 AP 用户态输出与 BSP 服务日志会交叉，`[RESIDENT] start` 可能被
    拆成 `[RES` + `[SERVICES] ...` + `IDENT] start`；精确文本不能作为就绪
    判据。这里直接走 /data 请求/响应，避免把串口格式抖动误报成启动失败。"""
    end = time.time() + timeout
    while time.time() < end:
        clear_output(serial)
        out = send_cmd(serial, "write /data/resident.in ping", 5)
        if out is not None and "Wrote " in out:
            resp = wait_for(serial, "cat /data/resident.out", "pong tick=", timeout=3)
            if resp is not None and "pong tick=" in resp:
                return True
        time.sleep(0.5)
    return False


def ensure_resident(serial, mark=None, require_new=False):
    """确保 residentd 已 active/healthy 且数据链路就绪。

    require_new=True 时只看 mark 之后的串口（同 boot restart / reboot），
    避免把上一次启动的 ready/tick 当成新实例。新实例的判定不依赖串口文本，
    而是 service list + 实际 ping：healthy 只表示槽位/用户上下文已建，不能
    证明数据链路已跑起来。"""
    if require_new:
        end = time.time() + 25
        out = None
        while time.time() < end:
            out = send_cmd(serial, "service list", 5)
            if service_resident_healthy(out):
                break
            time.sleep(0.8)
        else:
            raise RuntimeError("new residentd not active healthy after mark: %r" % (out,))
        if not wait_resident_ping(serial, 15):
            raise RuntimeError("new residentd data link not ready (ping timeout)")
        return
    region = serial.text
    out = send_cmd(serial, "service list")
    if out is None:
        raise RuntimeError("service list timeout")
    if "residentd  active  healthy" not in out:
        start = send_cmd(serial, "service start residentd", 20)
        if start is None or "residentd" not in start:
            raise RuntimeError("residentd did not start")
    end = time.time() + 10
    while time.time() < end:
        region = serial.since(mark) if require_new else serial.text
        if "[RESIDENT] data link ready" in region:
            break
        time.sleep(0.2)
    else:
        raise RuntimeError("residentd data link never became ready")
    end = time.time() + 8
    while time.time() < end:
        region = serial.since(mark) if require_new else serial.text
        if region.count("[RESIDENT] tick") >= 2:
            break
        time.sleep(0.1)
    else:
        raise RuntimeError("residentd tick < 2")


def parse_logstat(out):
    if not out:
        return None
    m = re.search(r"log=(-?\d+) old=(-?\d+)", out)
    return (int(m.group(1)), int(m.group(2))) if m else None


def clear_output(serial):
    """删除上一次响应，避免 wait_for 把旧 out 当成新请求的结果。"""
    send_cmd(serial, "rm /data/resident.out", 5)


def request(serial, cmd, expect, work):
    clear_output(serial)
    out = send_cmd(serial, "write /data/resident.in " + cmd)
    if out is None or "Wrote " not in out:
        raise RuntimeError("write request %r failed: %r" % (cmd, out))
    resp = wait_for(serial, "cat /data/resident.out", expect)
    if resp is None or expect not in resp:
        raise RuntimeError("response for %r missing %r: %r" % (cmd, expect, resp))
    with open(os.path.join(work, "response-%s.txt" % cmd.replace(":", "_")), "w",
              encoding="utf-8") as f:
        f.write(resp)
    return resp


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True)
    ap.add_argument("--smp", type=int, default=2)
    ap.add_argument("--workdir", required=True)
    args = ap.parse_args()

    os.makedirs(args.workdir, exist_ok=True)
    sockpath = os.path.join(args.workdir, "serial.sock")
    proc, mon, qlog = boot_common(args.img, args.smp, args.workdir,
                                  "unix:%s,server=on,wait=on" % sockpath)
    serial = None
    try:
        serial = Serial(sockpath)
        if not wait_shell(serial):
            raise RuntimeError("serial shell bypass not entered")
        ensure_resident(serial)

        list0 = send_cmd(serial, "service list")
        if list0 is None or "residentd  active  healthy" not in list0:
            raise RuntimeError("residentd not active/healthy before data test")
        with open(os.path.join(args.workdir, "service-list.txt"), "w", encoding="utf-8") as f:
            f.write(list0)

        request(serial, "ping", "pong tick=", args.workdir)
        request(serial, "status", "status tick=", args.workdir)
        ev = request(serial, "events", "events lines=", args.workdir)
        if "events lines=-1" in ev:
            raise RuntimeError("kernel event log unavailable for events command")
        request(serial, "echo:hello", "hello", args.workdir)

        # SEEK_END 语义：residentd 刚启动时 fd offset=0，旧占位实现会返回 0；
        # logstat 用 lseek(fd,0,SEEK_END) 读 residentd.log，应返回真实字节数。
        clear_output(serial)
        stat0 = send_cmd(serial, "write /data/resident.in logstat")
        if stat0 is None or "Wrote " not in stat0:
            raise RuntimeError("logstat request write failed")
        stat_out = wait_for(serial, "cat /data/resident.out", "log=")
        parsed = parse_logstat(stat_out)
        if parsed is None:
            raise RuntimeError("logstat did not return log/old sizes: %r" % (stat_out,))
        if parsed[0] <= 0:
            raise RuntimeError("SEEK_END returned no log size: %r" % (parsed,))
        with open(os.path.join(args.workdir, "logstat-before.txt"), "w", encoding="utf-8") as f:
            f.write(stat_out)

        # 日志轮转：logfill 连续写 120 条填充行，约 80 字节/条，超过 8192
        # 字节阈值后由 daemon 自己 rotate，不依赖 130 次 shell write（每次
        # write 还带 vfs_sync，慢且会撞 shell 行缓冲上限）。
        fill = request(serial, "logfill:120", "filled 120 fail=0", args.workdir)
        if "fail=0" not in fill:
            raise RuntimeError("logfill reported write failures: %r" % (fill,))
        clear_output(serial)
        stat1 = send_cmd(serial, "write /data/resident.in logstat")
        if stat1 is None or "Wrote " not in stat1:
            raise RuntimeError("post-rotate logstat write failed")
        stat_out = wait_for(serial, "cat /data/resident.out", "log=")
        parsed = parse_logstat(stat_out)
        if parsed is None:
            raise RuntimeError("post-rotate logstat did not return sizes: %r" % (stat_out,))
        if parsed[1] <= 0:
            raise RuntimeError("residentd.log.1 not created by rotation: %r" % (parsed,))
        if not (0 <= parsed[0] < 8192):
            raise RuntimeError("active log not reset after rotation: %r" % (parsed,))
        with open(os.path.join(args.workdir, "logstat-after.txt"), "w", encoding="utf-8") as f:
            f.write(stat_out or "")
        ls_data = send_cmd(serial, "ls /data")
        if ls_data is None or "residentd.log.1" not in ls_data:
            raise RuntimeError("residentd.log.1 missing after rotation: %r" % (ls_data,))
        with open(os.path.join(args.workdir, "ls-after-rotate.txt"), "w", encoding="utf-8") as f:
            f.write(ls_data)

        # 请求处理成功后 daemon 应删除请求文件；用 ls 检查目录项，避免
        # cat 的命令回显里也含 resident.in 造成假匹配。
        out = send_cmd(serial, "ls /data")
        if out is None or "resident.in" in out:
            raise RuntimeError("request file was not consumed")

        log = send_cmd(serial, "cat /data/residentd.log")
        if log is None:
            raise RuntimeError("residentd.log cat timeout")
        # 轮转后 start/ping 可能已经在 .1 里；两代合并做内容断言，但分别留证。
        log_old = send_cmd(serial, "cat /data/residentd.log.1")
        if log_old is None:
            log_old = ""
        for needle in ("[residentd] start", "heartbeat", "ping -> pong"):
            if needle not in log and needle not in log_old:
                raise RuntimeError("residentd.log/1 missing %r: %r" % (needle, log[-1000:]))
        with open(os.path.join(args.workdir, "residentd-log.txt"), "w", encoding="utf-8") as f:
            f.write(log)
        if log_old:
            with open(os.path.join(args.workdir, "residentd-log.1.txt"), "w", encoding="utf-8") as f:
                f.write(log_old)

        mem = send_cmd(serial, "meminfo")
        if mem is not None:
            with open(os.path.join(args.workdir, "meminfo-before-stop.txt"), "w", encoding="utf-8") as f:
                f.write(mem)
            # 回归守卫：AP 16KB 内核栈曾写穿相邻 pmm64，free/total 被清零；
            # 这里在数据写入后显式确认 pmm 统计仍然有效，避免下次只看到
            # “Failed to allocate stack”而不知道根因。
            if "Total:  0 MB" in mem or "Free:  0 MB" in mem:
                raise RuntimeError("pmm stats zeroed after data writes (per-CPU stack overflow?)")
        stop = send_cmd(serial, "service stop residentd", 20)
        if stop is None or "[SVC] stop residentd: ok" not in stop:
            raise RuntimeError("stop residentd failed")
        # stop 返回时 AP 用户上下文已退出，但 process64 槽位由同核调度
        # 下一轮回收；给一个 tick 再 start，避免把回收竞态误报成 start 失败。
        time.sleep(1.2)
        restart_mark = serial.mark()
        start = send_cmd(serial, "service start residentd", 20)
        if start is None or "[RESIDENT] spawn pid=" not in start:
            raise RuntimeError("restart residentd failed")
        ensure_resident(serial, mark=restart_mark, require_new=True)
        request(serial, "ping", "pong tick=", args.workdir)

        log2 = send_cmd(serial, "cat /data/residentd.log")
        log2_old = send_cmd(serial, "cat /data/residentd.log.1") or ""
        if log2 is None or (log2.count("[residentd] start") +
                            log2_old.count("[residentd] start")) < 2:
            raise RuntimeError("residentd.log did not append across restart")
        with open(os.path.join(args.workdir, "residentd-log-restart.txt"), "w", encoding="utf-8") as f:
            f.write(log2)

        # 跨 reboot：日志留在 P3，residentd 由 late boot 自动拉起。
        before = send_cmd(serial, "cat /data/residentd.log")
        before_old = send_cmd(serial, "cat /data/residentd.log.1") or ""
        start_before = ((before.count("[residentd] start") if before else 0) +
                        before_old.count("[residentd] start"))
        send_cmd(serial, "rm /data/resident.out")
        send_cmd(serial, "sync")
        reset_mark = serial.mark()
        # Hmp 会先读 monitor banner，再发 HMP 命令；直接 connect 后立刻
        # sendall 在 banner 尚未消费时会被 QEMU 当成噪声。
        hmp = Hmp(mon)
        hmp.sock.settimeout(2)
        hmp.sock.sendall(b"system_reset\n")
        time.sleep(0.8)
        try:
            hmp.sock.recv(4096)
        except OSError:
            pass
        hmp.sock.close()
        if not wait_shell(serial, mark=reset_mark):
            raise RuntimeError("post-reset shell not entered")
        ensure_resident(serial, mark=reset_mark, require_new=True)
        log3 = send_cmd(serial, "cat /data/residentd.log")
        log3_old = send_cmd(serial, "cat /data/residentd.log.1") or ""
        if log3 is None or (log3.count("[residentd] start") +
                            log3_old.count("[residentd] start")) < start_before + 1:
            raise RuntimeError("residentd.log did not append a new start across reboot")
        request(serial, "ping", "pong tick=", args.workdir)
        with open(os.path.join(args.workdir, "residentd-log-reboot.txt"), "w", encoding="utf-8") as f:
            f.write(log3)

        status = send_cmd(serial, "service status residentd")
        if status is None or "residentd  active  healthy" not in status:
            raise RuntimeError("residentd not healthy after reboot data test")
        with open(os.path.join(args.workdir, "service-status.txt"), "w", encoding="utf-8") as f:
            f.write(status)

        print("RESIDENT-DATA: PASS (ping/status/events/echo, restart, reboot persistence)")
        return 0
    except Exception as exc:
        print("RESIDENT-DATA: FAIL: %s" % exc)
        if serial is not None:
            print("---- service status ----")
            try:
                print(send_cmd(serial, "service status residentd", 5))
                print(send_cmd(serial, "ps", 5))
            except Exception as diag_exc:
                print("diag failed: %r" % (diag_exc,))
            print("---- serial tail ----")
            print(serial.text[-8000:])
        return 1
    finally:
        try:
            proc.terminate()
            proc.wait(timeout=5)
        except Exception:
            pass
        try:
            mon.close()
        except Exception:
            pass


if __name__ == "__main__":
    sys.exit(main())
