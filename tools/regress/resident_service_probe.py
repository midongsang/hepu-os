#!/usr/bin/env python3
"""OPEN-06 residentd 服务探针。

五个场景：
  lifecycle: `service start residentd` -> active/healthy -> 用户 tick ->
             `service stop residentd` 跨核终止 AP 用户进程 -> inactive ->
             同一 boot 再次 start 必须重新建线程/exec/出 tick -> 再 stop，
             shell 仍可用。
  desktop:   start 后执行 `hepu gui`，BSP 桌面拉起 /bin/logd.elf 并退出，
             同时 AP resident 继续 tick，验证两个用户态上下文并发。
  autostart: 不手工 start，验证 late boot 监督已自动拉起 residentd。
  stress:    连续 start/stop 超过 32 个 process64 槽，验证孤儿 ZOMBIE
             被回收；默认 40 轮，可用 RESIDENT_STRESS_CYCLES 覆盖。
  recover:   start 后 kill 用户 PID，监督器必须检测 liveness lost、退避
             重建成新线程并重新 tick，随后 stop 仍可收口。
  refuse:    `--smp 1` 下 service start 必须明确 -3，shell 仍可用。

这不是产品门禁；它验证第一个手工启动的真实用户态 daemon 的服务生命周期。
"""
import argparse
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gate64 import PROMPT, Serial, boot_common  # noqa: E402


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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True)
    ap.add_argument("--smp", type=int, default=2)
    ap.add_argument("--mode", choices=("lifecycle", "desktop", "recover", "refuse", "autostart", "stress"),
                    required=True)
    ap.add_argument("--workdir", required=True)
    args = ap.parse_args()

    os.makedirs(args.workdir, exist_ok=True)
    sockpath = os.path.join(args.workdir, "serial.sock")
    proc, mon, qlog = boot_common(args.img, args.smp, args.workdir,
                                  "unix:%s,server=on,wait=on" % sockpath)
    serial = None
    try:
        serial = Serial(sockpath)
        deadline = time.time() + 30
        while time.time() < deadline:
            serial.send("\r")
            time.sleep(0.08)
            if "[INIT] serial shell (pre-desktop) entered" in serial.text:
                break
        else:
            raise RuntimeError("serial shell bypass not entered")
        if not serial.wait_for(PROMPT, 5):
            raise RuntimeError("kernel shell prompt not found")
        serial.drain(quiet=0.5)

        list0 = send_cmd(serial, "service list")
        if list0 is None:
            raise RuntimeError("service list timeout after boot")

        # 默认镜像里 residentd 由 late boot 监督自动拉起；先确认并停掉，
        # 后续 lifecycle/recover/desktop 再走显式 start，保证断言边界清楚。
        autostarted = "residentd  active  healthy" in list0
        if autostarted:
            with open(os.path.join(args.workdir, "service-list-autostart.txt"), "w",
                      encoding="utf-8") as f:
                f.write(list0)
            end = time.time() + 10
            while time.time() < end and serial.text.count("[RESIDENT] tick") < 2:
                time.sleep(0.1)
            if serial.text.count("[RESIDENT] tick") < 2:
                raise RuntimeError("autostarted residentd produced < 2 ticks")
            if args.mode != "autostart":
                stop0 = send_cmd(serial, "service stop residentd", 20)
                if stop0 is None or "[SVC] stop residentd: ok" not in stop0:
                    raise RuntimeError("could not stop autostarted residentd")
                list0 = send_cmd(serial, "service list")
                if list0 is None or "services=7 active=6 healthy=1" not in list0:
                    raise RuntimeError("baseline after autostart stop is not 6 active / 1 healthy")
        elif "services=7 active=6 healthy=1" not in list0:
            raise RuntimeError("expected 7 services / 6 active / 1 healthy at baseline")
        with open(os.path.join(args.workdir, "service-list.txt"), "w",
                  encoding="utf-8") as f:
            f.write(list0)

        if args.mode == "autostart":
            if not autostarted:
                raise RuntimeError("residentd did not autostart before manual start")
            out = send_cmd(serial, "service status residentd")
            if out is None or "residentd  active  healthy" not in out or "pid=" not in out:
                raise RuntimeError("autostarted residentd is not active/healthy with pid")
            with open(os.path.join(args.workdir, "service-autostart.txt"), "w",
                      encoding="utf-8") as f:
                f.write(out)
            stop0 = send_cmd(serial, "service stop residentd", 20)
            if stop0 is None or "[SVC] stop residentd: ok" not in stop0:
                raise RuntimeError("stop autostarted residentd failed")
            stopped0 = send_cmd(serial, "service status residentd")
            if stopped0 is None or "residentd  inactive  unknown" not in stopped0:
                raise RuntimeError("autostarted residentd did not stop")
            alive = send_cmd(serial, "echo shell-alive")
            if alive is None or "shell-alive" not in alive:
                raise RuntimeError("shell not responsive after autostart stop")
            print("RESIDENT-SERVICE: PASS (late boot autostart + stop, shell alive)")
            return 0

        if args.mode == "stress":
            cycles = int(os.environ.get("RESIDENT_STRESS_CYCLES", "40"))
            if cycles < 33:
                raise RuntimeError("stress cycles must exceed 32 process64 slots")
            for i in range(1, cycles + 1):
                tick_before = serial.text.count("[RESIDENT] tick")
                start = send_cmd(serial, "service start residentd", 25)
                if start is None:
                    raise RuntimeError("stress cycle %d start timeout" % i)
                if "No free process slot" in start:
                    raise RuntimeError("process64 slots exhausted at cycle %d" % i)
                status = send_cmd(serial, "service status residentd")
                if status is None or "residentd  active  healthy" not in status:
                    raise RuntimeError("stress cycle %d not active/healthy" % i)
                end = time.time() + 5
                while time.time() < end and serial.text.count("[RESIDENT] tick") < tick_before + 1:
                    time.sleep(0.1)
                if serial.text.count("[RESIDENT] tick") < tick_before + 1:
                    raise RuntimeError("stress cycle %d produced no tick" % i)
                stop = send_cmd(serial, "service stop residentd", 20)
                if stop is None or "[SVC] stop residentd: ok" not in stop:
                    raise RuntimeError("stress cycle %d stop failed" % i)
                stopped = send_cmd(serial, "service status residentd")
                if stopped is None or "residentd  inactive  unknown" not in stopped:
                    raise RuntimeError("stress cycle %d not inactive" % i)
                if i % 10 == 0:
                    print("stress: %d/%d cycles" % (i, cycles))
            time.sleep(0.5)
            ps = send_cmd(serial, "ps")
            if ps is None or "residentd" in ps:
                raise RuntimeError("orphan residentd still visible in ps after stress")
            with open(os.path.join(args.workdir, "stress-ps.txt"), "w",
                      encoding="utf-8") as f:
                f.write(ps)
            final = send_cmd(serial, "service start residentd", 25)
            if final is None:
                raise RuntimeError("final start after stress timed out")
            fstatus = send_cmd(serial, "service status residentd")
            if fstatus is None or "residentd  active  healthy" not in fstatus:
                raise RuntimeError("no free slot for final start after stress")
            fstop = send_cmd(serial, "service stop residentd", 20)
            if fstop is None or "[SVC] stop residentd: ok" not in fstop:
                raise RuntimeError("final stop after stress failed")
            print("RESIDENT-SERVICE: PASS (%d start/stop cycles, no slot exhaustion)" % cycles)
            return 0

        if args.mode == "refuse":
            out = send_cmd(serial, "service start residentd", 10)
            if out is None or "code=-3" not in out:
                raise RuntimeError("SMP1 service start was not refused with -3")
            alive = send_cmd(serial, "echo shell-alive")
            if alive is None or "shell-alive" not in alive:
                raise RuntimeError("shell not responsive after SMP1 refusal")
            with open(os.path.join(args.workdir, "service-refuse.txt"), "w",
                      encoding="utf-8") as f:
                f.write(out + alive)
            print("RESIDENT-SERVICE: PASS (SMP1 refusal code=-3, shell alive)")
            return 0

        out = send_cmd(serial, "service start residentd", 20)
        if out is None:
            raise RuntimeError("service start timeout")
        for needle in (
            "[SERVICES] start: residentd",
            "[RESIDENT] spawn pid=",
        ):
            if needle not in out:
                raise RuntimeError("service start missing %r" % needle)
        with open(os.path.join(args.workdir, "service-start.txt"), "w",
                  encoding="utf-8") as f:
            f.write(out)

        end = time.time() + 8
        while time.time() < end and serial.text.count("[RESIDENT] tick") < 2:
            time.sleep(0.1)
        if serial.text.count("[RESIDENT] tick") < 2:
            raise RuntimeError("resident ticks < 2")

        status = send_cmd(serial, "service status residentd")
        if status is None or "residentd  active  healthy" not in status or "pid=" not in status:
            raise RuntimeError("residentd not active/healthy with pid")
        with open(os.path.join(args.workdir, "service-status.txt"), "w",
                  encoding="utf-8") as f:
            f.write(status)

        if args.mode == "lifecycle":
            stop = send_cmd(serial, "service stop residentd", 20)
            if stop is None:
                raise RuntimeError("service stop timeout")
            for needle in (
                "[SERVICES] stop: residentd",
                "[USER64] Cross-CPU kill requested for PID",
                "[SVC] stop residentd: ok",
            ):
                if needle not in stop:
                    raise RuntimeError("service stop missing %r" % needle)
            with open(os.path.join(args.workdir, "service-stop.txt"), "w",
                      encoding="utf-8") as f:
                f.write(stop)

            stopped = send_cmd(serial, "service status residentd")
            if stopped is None or "residentd  inactive  unknown" not in stopped:
                raise RuntimeError("residentd not inactive after stop")

            # 同 boot 重启：stop 后再次 start 必须重新建线程、重新 exec、
            # 并再次产生 tick；只断言“没报错”不算通过。
            tick_before = serial.text.count("[RESIDENT] tick")
            again = send_cmd(serial, "service start residentd", 25)
            if again is None:
                raise RuntimeError("service restart timeout")
            for needle in (
                "[PROC64] Created process: residentd",
                "[RESIDENT] spawn pid=",
                "[USER64] Created ELF user process /bin/resident.elf",
            ):
                if needle not in again:
                    raise RuntimeError("service restart missing %r" % needle)
            with open(os.path.join(args.workdir, "service-start2.txt"), "w",
                      encoding="utf-8") as f:
                f.write(again)

            end = time.time() + 8
            while time.time() < end and serial.text.count("[RESIDENT] tick") < tick_before + 2:
                time.sleep(0.1)
            if serial.text.count("[RESIDENT] tick") < tick_before + 2:
                raise RuntimeError("resident ticks < 2 after restart")

            status2 = send_cmd(serial, "service status residentd")
            if status2 is None or "residentd  active  healthy" not in status2 or "pid=" not in status2:
                raise RuntimeError("residentd not active/healthy after restart")
            with open(os.path.join(args.workdir, "service-status2.txt"), "w",
                      encoding="utf-8") as f:
                f.write(status2)

            stop2 = send_cmd(serial, "service stop residentd", 20)
            if stop2 is None or "[SVC] stop residentd: ok" not in stop2:
                raise RuntimeError("service stop after restart failed")
            stopped2 = send_cmd(serial, "service status residentd")
            if stopped2 is None or "residentd  inactive  unknown" not in stopped2:
                raise RuntimeError("residentd not inactive after restart/stop")
            alive = send_cmd(serial, "echo shell-alive")
            if alive is None or "shell-alive" not in alive:
                raise RuntimeError("shell not responsive after restart")
            with open(os.path.join(args.workdir, "service-lifecycle.txt"), "w",
                      encoding="utf-8") as f:
                f.write(stop + stopped + again + status2 + stop2 + stopped2 + alive)
            print("RESIDENT-SERVICE: PASS (start/stop/restart/stop, shell alive)")
            return 0

        if args.mode == "recover":
            # 用户进程被 kill 后线程自摘，services_monitor 应检测失败并重建。
            tick_before = serial.text.count("[RESIDENT] tick")
            m = serial.mark()
            killed = send_cmd(serial, "kill 100", 10)
            if killed is None or "kill: pid" not in killed or "terminated" not in killed:
                raise RuntimeError("kill 100 did not reach user process")
            with open(os.path.join(args.workdir, "recover-kill.txt"), "w",
                      encoding="utf-8") as f:
                f.write(killed)

            end = time.time() + 15
            body = ""
            while time.time() < end:
                body = serial.since(m)
                if ("[SERVICES] liveness lost: residentd" in body and
                        "[SERVICES] retry after backoff: residentd" in body and
                        "[PROC64] Created process: residentd" in body and
                        "[RESIDENT] tick" in body):
                    break
                time.sleep(0.1)
            for needle in (
                "[SERVICES] liveness lost: residentd",
                "[SERVICES] retry after backoff: residentd",
                "[SERVICES] start: residentd",
                "[PROC64] Created process: residentd",
                "[RESIDENT] spawn pid=",
            ):
                if needle not in body:
                    raise RuntimeError("auto recovery missing %r" % needle)
            with open(os.path.join(args.workdir, "recover-body.txt"), "w",
                      encoding="utf-8") as f:
                f.write(body)

            end = time.time() + 8
            while time.time() < end and serial.text.count("[RESIDENT] tick") < tick_before + 1:
                time.sleep(0.1)
            if serial.text.count("[RESIDENT] tick") < tick_before + 1:
                raise RuntimeError("no tick after auto recovery")

            status2 = send_cmd(serial, "service status residentd")
            if status2 is None or "residentd  active  healthy" not in status2:
                raise RuntimeError("residentd not active/healthy after auto recovery")
            with open(os.path.join(args.workdir, "recover-status.txt"), "w",
                      encoding="utf-8") as f:
                f.write(status2)

            stop = send_cmd(serial, "service stop residentd", 20)
            if stop is None or "[SVC] stop residentd: ok" not in stop:
                raise RuntimeError("service stop after auto recovery failed")
            stopped = send_cmd(serial, "service status residentd")
            if stopped is None or "residentd  inactive  unknown" not in stopped:
                raise RuntimeError("residentd not inactive after auto recovery stop")
            alive = send_cmd(serial, "echo shell-alive")
            if alive is None or "shell-alive" not in alive:
                raise RuntimeError("shell not responsive after auto recovery")
            with open(os.path.join(args.workdir, "recover-lifecycle.txt"), "w",
                      encoding="utf-8") as f:
                f.write(killed + body + status2 + stop + stopped + alive)
            print("RESIDENT-SERVICE: PASS (auto recovery + stop, shell alive)")
            return 0

        # desktop 场景
        m = serial.mark()
        serial.send(" hepu gui\r")
        end = time.time() + 25
        desk = False
        while time.time() < end:
            body = serial.since(m)
            if "[DESKTOP64] Desktop running with mouse support" in body:
                desk = True
                break
            if "panic" in body.lower() or "exception" in body.lower():
                raise RuntimeError("desktop panic while residentd runs")
            time.sleep(0.1)
        if not desk:
            raise RuntimeError("desktop did not start while residentd runs")

        # P3-1：desktop 周期 logd 走 quiet exec（不再打逐行 ELF 加载/退出日志），
        # 无法再用 kernel spawn/Returned 行判活；以 logd 自身 consumed 行和
        # resident 30s 低频心跳为准。
        desk_mark = serial.mark()
        end = time.time() + 35
        tick_after = ""
        while time.time() < end:
            body = serial.since(m)
            tick_after = serial.since(desk_mark)
            if "[LOGD] consumed=" in body and "[RESIDENT] tick" in tick_after:
                break
            time.sleep(0.2)
        body = serial.since(m)
        if "[LOGD] consumed=" not in body:
            raise RuntimeError("desktop logd did not write events")
        if "[RESIDENT] tick" not in tick_after:
            raise RuntimeError("resident stopped during desktop/logd (no 30s heartbeat within 35s)")
        if "[SERVICES] gui active healthy" not in serial.text:
            raise RuntimeError("gui service did not upgrade to healthy")
        with open(os.path.join(args.workdir, "service-desktop.txt"), "w",
                  encoding="utf-8") as f:
            f.write(body)
        print("RESIDENT-SERVICE: PASS (desktop logd exit + AP resident ticks)")
        return 0
    except Exception as e:
        print("RESIDENT-SERVICE: FAIL: %s" % e)
        if serial is not None:
            print("---- serial tail ----")
            print(serial.text[-6000:])
        return 1
    finally:
        if serial is not None:
            try:
                with open(os.path.join(args.workdir, "serial.txt"), "w",
                          encoding="utf-8") as f:
                    f.write(serial.text)
            except Exception:
                pass
            serial.close()
        try:
            proc.terminate()
            proc.wait(timeout=5)
        except Exception:
            proc.kill()
        qlog.close()


if __name__ == "__main__":
    sys.exit(main())
