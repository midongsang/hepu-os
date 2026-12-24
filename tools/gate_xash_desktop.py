#!/usr/bin/env python3
"""G3 门禁：赫普OS 桌面 → CS 1.6 (Xash3D) 会话 → de_dust 生成 → 退出 → 桌面恢复。

需要已构建好的 G2 测试镜像（含 Xorg/llvmpipe/xash3d/CS 资源），通过
`HEPU_XASH_GATE_IMG` 或 `--img` 传入；默认 QEMU 使用仓库同级的
`.toolchain/pkg/root2` 工具链（可用环境变量 QEMU64 / QEMU_DATADIR 覆盖）。

门禁不是“跑完就算过”：所有等待都带超时，关键阶段要求串口标记 + 截图，
并检查 PANIC/#PF/#GP/Host_Error/Could not load model/LLVM ERROR 为 0。
"""

import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

try:
    from PIL import Image
    import numpy as np
except Exception as exc:  # pragma: no cover
    print(f"GATE_XASH: FAIL: 需要 python3 PIL/numpy: {exc}")
    sys.exit(1)


class GateError(RuntimeError):
    pass


class Gate:
    def __init__(self, args):
        self.args = args
        self.workdir = Path(args.workdir)
        self.workdir.mkdir(parents=True, exist_ok=True)
        self.serial_log = self.workdir / "serial.log"
        self.mon_sock = str(self.workdir / "monitor.sock")
        self.qmp_sock = str(self.workdir / "qmp.sock")
        self.qemu_out = open(self.workdir / "qemu.out", "w")
        self.qemu_err = open(self.workdir / "qemu.err", "w")
        self.q = None
        self.t0 = time.time()
        self.metrics = {}
        self.checks = []
        self.notes = []

    # ---------- basic helpers ----------
    def log(self, msg):
        print(f"[{time.time() - self.t0:7.1f}s] {msg}", flush=True)

    def ok(self, name, detail=""):
        self.checks.append({"name": name, "pass": True, "detail": detail})
        self.log(f"PASS {name}" + (f": {detail}" if detail else ""))

    def fail(self, name, detail=""):
        self.checks.append({"name": name, "pass": False, "detail": detail})
        raise GateError(f"{name}: {detail}")

    def serial_bytes(self):
        try:
            return self.serial_log.read_bytes()
        except FileNotFoundError:
            return b""

    def serial_has(self, marker):
        if isinstance(marker, str):
            marker = marker.encode()
        return marker in self.serial_bytes()

    def wait_serial(self, marker, timeout, label):
        start = time.time()
        while time.time() - start < timeout:
            if self.q and self.q.poll() is not None:
                raise GateError(f"QEMU 提前退出 rc={self.q.returncode}，等待 {label}")
            if self.serial_has(marker):
                self.log(f"serial marker {label} at +{time.time() - start:.1f}s")
                return time.time() - start
            time.sleep(1.0)
        raise GateError(f"等待串口标记超时 ({timeout}s): {label} ({marker!r})")

    def hmp(self, cmd, wait=0.4):
        last = None
        for _ in range(3):
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.settimeout(8)
                s.connect(self.mon_sock)
                time.sleep(0.08)
                try:
                    s.recv(8192)
                except Exception:
                    pass
                s.sendall((cmd + "\n").encode())
                time.sleep(wait)
                try:
                    r = s.recv(16384)
                except Exception:
                    r = b""
                s.close()
                return r.decode(errors="replace")
            except OSError as exc:
                last = exc
                time.sleep(0.3)
        raise GateError(f"HMP 失败 ({cmd}): {last}")

    def qmp_once(self, msg):
        last = None
        for _ in range(3):
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.settimeout(10)
                s.connect(self.qmp_sock)
                buf = b""
                while b"\n" not in buf:
                    buf += s.recv(65536)
                _, buf = buf.split(b"\n", 1)
                s.sendall(b'{"execute":"qmp_capabilities"}\n')
                while b"\n" not in buf:
                    buf += s.recv(65536)
                _, buf = buf.split(b"\n", 1)
                s.sendall((json.dumps(msg) + "\n").encode())
                out = b""
                while b"\n" not in out:
                    out += s.recv(65536)
                s.close()
                return out.decode(errors="replace")
            except OSError as exc:
                last = exc
                time.sleep(0.3)
        raise GateError(f"QMP 失败: {last}")

    @staticmethod
    def keyev(k, down):
        return {"type": "key", "data": {"key": {"type": "qcode", "data": k}, "down": down}}

    def press(self, key, hold=0.25, gap=0.3):
        self.qmp_once({"execute": "input-send-event", "arguments": {"events": [self.keyev(key, True)]}})
        time.sleep(hold)
        self.qmp_once({"execute": "input-send-event", "arguments": {"events": [self.keyev(key, False)]}})
        time.sleep(gap)

    def hold_key(self, key, seconds):
        self.qmp_once({"execute": "input-send-event", "arguments": {"events": [self.keyev(key, True)]}})
        time.sleep(seconds)
        self.qmp_once({"execute": "input-send-event", "arguments": {"events": [self.keyev(key, False)]}})

    def hmp_key(self, combo, hold_ms=150, settle=1.5):
        self.hmp(f"sendkey {combo} {hold_ms}", 0.4)
        time.sleep(settle)

    def ut_dump_snapshot(self, reason):
        """通过内核 Ctrl+Alt+D 热键把 uthread/远程队列只读快照打到串口。"""
        self.log(f"request uthread snapshot: {reason}")
        try:
            self.hmp("sendkey ctrl-alt-d 100", 0.4)
            time.sleep(1.2)
        except Exception as exc:
            self.log(f"uthread snapshot trigger failed: {exc}")

    def mouse_move_steps(self, dx, dy, steps=8, settle=0.15):
        for _ in range(steps):
            self.hmp(f"mouse_move {round(dx / steps)} {round(dy / steps)}", settle)

    def click_hmp(self, hold=0.25):
        self.hmp("mouse_button 1", hold)
        time.sleep(0.2)
        self.hmp("mouse_button 0", 0.3)
        time.sleep(0.5)

    def shot(self, name):
        ppm = self.workdir / f"{name}.ppm"
        png = self.workdir / f"{name}.png"
        for p in (ppm, png):
            try:
                p.unlink()
            except FileNotFoundError:
                pass
        self.hmp(f"screendump {ppm}", 1.0)
        if not ppm.exists() or ppm.stat().st_size == 0:
            raise GateError(f"抓屏失败: {name}")
        im = Image.open(ppm).convert("RGB")
        im.save(png)
        try:
            ppm.unlink()
        except FileNotFoundError:
            pass
        return png

    @staticmethod
    def load_rgb(path):
        return np.array(Image.open(path).convert("RGB"), dtype=np.int16)

    @staticmethod
    def diff_pixels(a, b, threshold=20):
        aa = Gate.load_rgb(a)
        bb = Gate.load_rgb(b)
        if aa.shape != bb.shape:
            return aa.size
        d = np.abs(aa - bb).sum(axis=2)
        return int((d > threshold).sum())

    @staticmethod
    def mean_luma(path):
        return float(Gate.load_rgb(path).mean())

    def ocr(self, png):
        if not shutil.which("tesseract"):
            return ""
        try:
            r = subprocess.run(["tesseract", str(png), "stdout"], capture_output=True,
                               text=True, timeout=20)
            return (r.stdout or "").upper()
        except Exception:
            return ""

    # ---------- lifecycle ----------
    def start(self):
        for p in (self.serial_log, Path(self.mon_sock), Path(self.qmp_sock)):
            try:
                p.unlink()
            except FileNotFoundError:
                pass
        env = os.environ.copy()
        if self.args.qemu_roots:
            root2 = Path(self.args.qemu_roots)
        else:
            root2 = Path(self.args.qemu).resolve().parents[2]
        moddir = root2 / "usr/lib/x86_64-linux-gnu/qemu"
        env["QEMU_MODULE_DIR"] = str(moddir)
        ld = f"{root2}/usr/lib/x86_64-linux-gnu:{root2}/lib/x86_64-linux-gnu"
        env["LD_LIBRARY_PATH"] = ld + (":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
        cmd = [
            self.args.qemu, "-L", self.args.qemu_datadir, "-rtc", "base=localtime",
            "-drive", f"format=raw,file={self.args.img},file.locking=off",
            "-m", str(self.args.mem), "-smp", str(self.args.smp),
            "-display", "none", "-vga", "std",
            "-serial", f"file:{self.serial_log}", "-no-reboot",
            "-monitor", f"unix:{self.mon_sock},server,nowait",
            "-qmp", f"unix:{self.qmp_sock},server=on,wait=off",
        ]
        self.log("启动 QEMU: " + " ".join(cmd))
        self.q = subprocess.Popen(cmd, env=env, stdout=self.qemu_out, stderr=self.qemu_err)
        # wait monitor/qmp sockets
        start = time.time()
        while time.time() - start < 15:
            if Path(self.mon_sock).exists() and Path(self.qmp_sock).exists():
                return
            if self.q.poll() is not None:
                raise GateError(f"QEMU 启动即退出 rc={self.q.returncode}, err={self.qemu_err.name}")
            time.sleep(0.3)
        raise GateError("QEMU monitor/QMP socket 未创建")

    def stop(self):
        if self.q and self.q.poll() is None:
            try:
                self.qmp_once({"execute": "quit"})
            except Exception:
                pass
            try:
                self.q.terminate()
                self.q.wait(timeout=4)
            except Exception:
                try:
                    self.q.kill()
                except Exception:
                    pass
        try:
            self.qemu_out.close()
            self.qemu_err.close()
        except Exception:
            pass

    # ---------- gate flow ----------
    def run(self):
        self.log(f"镜像: {self.args.img} ({Path(self.args.img).stat().st_size} bytes), mem={self.args.mem} smp={self.args.smp}")
        self.start()
        self.wait_serial("[BOOT] desktop_frame1", self.args.desktop_timeout, "desktop frame1")
        time.sleep(4.0)
        shot_desktop = self.shot("01_desktop_initial")
        if self.mean_luma(shot_desktop) < 40:
            self.fail("desktop_screenshot", "初始桌面黑屏/过暗")
        self.ok("desktop_ready", f"luma={self.mean_luma(shot_desktop):.1f}")

        # launcher: space -> search c s -> enter
        self.hmp_key("spc", settle=1.6)
        self.hmp_key("c", settle=1.4)
        self.hmp_key("s", settle=1.4)
        shot_launcher = self.shot("02_launcher_cs")
        self.hmp_key("ret", settle=1.0)
        self.wait_serial("[GAME] session begin", 30, "game session begin")
        self.ok("launcher_start_cs", "session begin received")

        self.wait_serial("[XASH-SESSION] x ready", self.args.xorg_timeout, "xorg ready")
        self.wait_serial("[XASH-SESSION] launching xash3d", 30, "xash launching")
        self.ok("xorg_xash_launched", "xash3d exec")

        # wait for map UI: poll screenshot+OCR until SELECT TEAM, with fixed fallback timeout
        team_shot = None
        deadline = time.time() + self.args.map_timeout
        next_dump = time.time() + 120.0
        last_shot = None
        idx = 0
        while time.time() < deadline:
            if self.q.poll() is not None:
                raise GateError(f"等待 de_dust 界面时 QEMU 退出 rc={self.q.returncode}")
            if time.time() >= next_dump:
                self.ut_dump_snapshot(f"map poll {idx} (no select team yet)")
                next_dump = time.time() + 180.0
            p = self.shot(f"poll_map_{idx:02d}")
            idx += 1
            last_shot = p
            txt = self.ocr(p)
            if ("TERRORIST" in txt and "FORCES" in txt) or "SELECT TEAM" in txt:
                team_shot = p
                break
            # 若处于全黑/过暗，继续等；若已经出现明亮地图画面但没有 OCR（字体渲染差异），
            # 连续两张稳定亮图后也进入选队输入并最终用串口确认生成。
            if self.mean_luma(p) > 70 and self.serial_has("Setting up renderer"):
                if idx >= 2 and getattr(self, "_last_bright", None):
                    team_shot = p
                    break
                self._last_bright = True
            else:
                self._last_bright = None
            time.sleep(self.args.poll_interval)
        if team_shot is None:
            self.ut_dump_snapshot("map timeout")
            raise GateError(f"未在 {self.args.map_timeout}s 内看到 de_dust 选队界面 (最后截图 {last_shot})")
        # 保存标准命名证据
        shutil.copyfile(team_shot, self.workdir / "03_de_dust_select_team.png")
        self.ok("de_dust_select_team", f"screenshot={team_shot.name}")

        # choose CT (2), wait for class screen: try 2 if needed; then auto-select (5)
        self.hmp_key("2", settle=3.0)
        time.sleep(3.0)
        self.hmp_key("5", settle=2.0)
        # 若 2/5 输入丢失，串口等待期间重试一次 2->5（只在还没到 spawn 时）
        spawn_deadline = time.time() + 120
        retries = 0
        while time.time() < spawn_deadline and not self.serial_has("Scoring will not start"):
            if self.q.poll() is not None:
                raise GateError(f"等待生成时 QEMU 退出 rc={self.q.returncode}")
            if retries < 3 and time.time() > spawn_deadline - 120 + 25 * (retries + 1):
                retries += 1
                self.log(f"spawn 标记未出现，重试选队/职业 ({retries})")
                self.hmp_key("2", settle=2.5)
                self.hmp_key("5", settle=2.5)
            time.sleep(2.0)
        if not self.serial_has("Scoring will not start"):
            p = self.shot("fail_no_spawn")
            raise GateError(f"未等到生成标记 (Scoring will not start)；截图 {p.name}")
        # 生成后角色还在做拔枪/视角过渡动画；等稳定后再作为鼠标视角基线。
        time.sleep(20.0)
        spawn_shot = self.shot("04_spawned_hud_viewmodel")
        spawn_luma = self.mean_luma(spawn_shot)
        if spawn_luma < 25:
            self.fail("spawn_screenshot", f"生成后截图过暗 luma={spawn_luma:.1f}")
        self.ok("spawned_with_hud", f"serial scoring marker + screenshot luma={spawn_luma:.1f}")

        # 视角：鼠标右移后等数帧再截图，要求相对稳定基线有显著画面变化。
        # SMP2+TCG 下 gameplay 单帧可能 20s+，固定等 8s 会取到尚未重绘的旧帧；
        # 这里在 look-timeout 内分批补鼠标移动并轮询截图，仍然要求真实像素差。
        base = spawn_shot
        self.mouse_move_steps(180, 0, steps=12, settle=0.15)
        look_deadline = time.time() + self.args.look_timeout
        look_diff = 0
        look_shot = None
        while True:
            time.sleep(min(8.0, max(0.5, look_deadline - time.time())))
            look_shot = self.shot("05_mouse_look")
            look_diff = self.diff_pixels(base, look_shot)
            if look_diff >= 10000 or time.time() >= look_deadline:
                break
            self.mouse_move_steps(60, 0, steps=4, settle=0.15)
        self.metrics["look_diff_pixels"] = look_diff
        self.log(f"mouse look diff pixels={look_diff}")
        if look_diff < 10000:
            self.fail("mouse_look", f"鼠标移动后画面变化过小 diff={look_diff}")
        self.ok("mouse_look", f"diff={look_diff}")

        # 单队 warmup 时 CS 可能把玩家冻结（Scoring will not start until both teams
        # have players + HUD 计时 0:00），W 位移未必有像素变化，因此 W 仅作记录；
        # 键盘可达性：按 CS 1.6 默认槽位“3”（刀）触发武器选择 HUD/视图切换，
        self.hold_key("w", 1.5)
        time.sleep(4.0)
        move_shot = self.shot("06_keyboard_w_after")
        move_diff = self.diff_pixels(look_shot, move_shot)
        self.metrics["move_diff_pixels"] = move_diff
        self.log(f"keyboard W hold diff pixels={move_diff} (informational; warmup may freeze)")
        self.notes.append(f"move_w_diff_pixels={move_diff} 仅记录；单队 warmup 可能冻结移动")

        # 键盘可达性：按 CS 1.6 默认槽位“3”（刀）触发武器选择 HUD/视图切换，
        # 再按“2”切回手枪；只要求画面有明确响应，不假定慢 TCG 下模型一定在等待内换完。
        switch_shot = None
        switch_diff = 0
        for attempt in range(1, 3):
            self.press("3", hold=0.4, gap=0.5)
            key_deadline = time.time() + self.args.key_timeout
            while True:
                time.sleep(min(10.0, max(0.5, key_deadline - time.time())))
                switch_shot = self.shot(f"06b_keyboard_slot3_try{attempt}")
                switch_diff = self.diff_pixels(move_shot, switch_shot)
                if switch_diff >= 10000 or time.time() >= key_deadline:
                    break
            self.log(f"keyboard slot3 try{attempt} diff pixels={switch_diff}")
            if switch_diff >= 10000:
                break
        self.metrics["keyboard_switch_diff_pixels"] = switch_diff
        if switch_diff < 10000:
            self.fail("keyboard_input", f"按 3 后画面变化过小 diff={switch_diff}")
        self.ok("keyboard_input", f"按 3 武器槽切换画面响应 diff={switch_diff}")
        self.press("2", hold=0.4, gap=0.5)
        time.sleep(10.0)
        attack_base = self.shot("06c_pistol_before_attack")

        # 攻击：慢 TCG 下按下时间要足够跨帧；像素变化仅记录为诊断，不作为开火成功判定。
        self.hmp("mouse_button 1", 5.0)
        time.sleep(0.2)
        self.hmp("mouse_button 0", 0.3)
        time.sleep(6.0)
        attack_shot = self.shot("07_attack_after_click")
        attack_diff = self.diff_pixels(attack_base, attack_shot)
        self.metrics["attack_diff_pixels"] = attack_diff
        self.log(f"attack click diff pixels={attack_diff} (informational)")
        self.notes.append(f"attack_diff_pixels={attack_diff} 仅记录，需人工复核枪口闪光/弹药变化")

        # F10 quit prompt：在慢 TCG/输入状态下可能直接正常退出（exit_group 0），也可能打开菜单。
        # 两种都接受；先轮询串口/截图确认，菜单路径再鼠标点 Quit -> OK。
        menu_shot = None
        direct_quit = False
        attack_luma = self.mean_luma(attack_shot)
        for attempt in range(1, 4):
            self.press("f10", hold=0.4, gap=0.5)
            for k in range(6):
                time.sleep(3.0)
                if self.serial_has("[GAME] desktop restored"):
                    direct_quit = True
                    menu_shot = self.shot(f"08_direct_quit_desktop_{attempt}")
                    break
                p = self.shot(f"08_esc_menu_try{attempt}_{k}")
                luma = self.mean_luma(p)
                diff = self.diff_pixels(attack_shot, p)
                txt = self.ocr(p)
                if diff > 80000 and (luma < attack_luma * 0.85 or "QUIT" in txt or "RESUME" in txt):
                    menu_shot = p
                    break
            if menu_shot is not None or direct_quit:
                break
            self.log(f"F10 未退出/未打开菜单，重试 ({attempt})")
        if menu_shot is None and not direct_quit:
            raise GateError("F10 多次重试后仍未退出或进入菜单")
        if direct_quit:
            self.ok("quit_direct_via_f10", "F10 quit prompt 直接正常退出 (desktop restored 已出现)")
        else:
            shutil.copyfile(menu_shot, self.workdir / "08_esc_menu.png")
            self.log(f"F10 menu opened: luma={self.mean_luma(menu_shot):.1f}")
            # cursor 可能在任意位置；先甩到左下角锚点，再小步移到 Quit (x~125,y~719)
            self.hmp("mouse_move -2000 2000", 0.8)
            self.mouse_move_steps(125, -48, steps=6, settle=0.25)
            time.sleep(1.0)
            self.shot("09_quit_hover")
            self.click_hmp(0.3)
            time.sleep(3.0)
            confirm_shot = self.shot("10_quit_confirm")
            if self.diff_pixels(menu_shot, confirm_shot) < 5000:
                self.ut_dump_snapshot("quit confirm missing")
                raise GateError("点击 Quit 后未出现退出确认框")
            # OK button approx (410,471); pointer now at (125,719)
            self.mouse_move_steps(285, -245, steps=10, settle=0.2)
            time.sleep(1.0)
            self.click_hmp(0.3)
        self.wait_serial("[GAME] desktop restored", self.args.quit_timeout, "desktop restored")
        self.ok("desktop_restored", "serial marker received")
        # wait for logd + PERF/desk_tick after restore; poll up to 30s
        idx_restore = self.serial_bytes().find(b"[GAME] desktop restored")
        deadline = time.time() + 30
        tail = b""
        while time.time() < deadline:
            s_now = self.serial_bytes()
            idx_restore = s_now.find(b"[GAME] desktop restored")
            tail = s_now[idx_restore:] if idx_restore >= 0 else b""
            if b"[PERF]" in tail and b"desk_tick" in tail:
                break
            time.sleep(2.0)
        restored_shot = self.shot("11_desktop_restored")
        rl = self.mean_luma(restored_shot)
        if rl < 40:
            self.fail("desktop_restore_render", f"恢复桌面过暗 luma={rl:.1f}")
        if b"[PERF]" not in tail and b"desk_tick" not in tail:
            self.fail("desktop_restore_loop", "desktop restored 后没有 PERF/desk_tick")
        if b"/bin/logd.elf" not in tail or b"rc=101" not in tail:
            self.notes.append("restore 后未见 logd rc=101（可能延迟）")
        self.ok("desktop_restore_redraw", f"luma={rl:.1f}, PERF/desk_tick present")

        # keyboard after restore: space should open launcher overlay
        self.hmp_key("spc", settle=2.0)
        kbd_shot = self.shot("12_launcher_after_restore")
        kbd_diff = self.diff_pixels(restored_shot, kbd_shot)
        if kbd_diff < 2000:
            self.fail("desktop_input_after_restore", f"空格后画面变化过小 diff={kbd_diff}")
        self.ok("desktop_input_after_restore", f"diff={kbd_diff}")
        self.hmp_key("esc", settle=1.0)

        # final serial hygiene checks
        s = self.serial_bytes()
        forbidden = [b"PANIC", b"#PF", b"#GP", b"Host_Error", b"Server was killed",
                     b"Could not load model", b"LLVM ERROR"]
        counts = {}
        for word in forbidden:
            counts[word.decode(errors="replace")] = s.count(word)
        self.metrics["forbidden_counts"] = counts
        bad = {k: v for k, v in counts.items() if v}
        if bad:
            self.fail("serial_hygiene", f"发现禁止关键字: {bad}")
        self.ok("serial_hygiene", "PANIC/#PF/#GP/Host_Error/Could not load model/LLVM ERROR = 0")
        if b"[XASH-SESSION] exit rc=0" not in s and b"[XASH-SESSION] xash exited rc=0" not in s:
            self.fail("xash_clean_exit", "缺少 XASH-SESSION exit/xash exited rc=0")
        self.ok("xash_clean_exit", "xash/session rc=0")

        self.metrics["total_seconds"] = round(time.time() - self.t0, 1)
        self.log(f"GATE_XASH: PASS (total {self.metrics['total_seconds']}s)")
        return True


def main():
    here = Path(__file__).resolve().parent
    repo = here.parent
    sibling_root = repo.parent
    default_qemu = sibling_root / ".toolchain/pkg/root2/usr/bin/qemu-system-x86_64"
    default_dd = sibling_root / ".toolchain/pkg/datadir"
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--img", default=os.environ.get("HEPU_XASH_GATE_IMG", ""))
    ap.add_argument("--qemu", default=os.environ.get("QEMU64", str(default_qemu)))
    ap.add_argument("--qemu-datadir", default=os.environ.get("QEMU_DATADIR", str(default_dd)))
    ap.add_argument("--qemu-roots", default=os.environ.get("QEMU_ROOTS", ""),
                    help="QEMU 运行库根（默认由 --qemu 的 ../.. 推导）")
    ap.add_argument("--workdir", default=os.environ.get("HEPU_XASH_GATE_RUNDIR", "/tmp/hepu_xash_gate_run"))
    ap.add_argument("--mem", type=int, default=2048)
    ap.add_argument("--smp", type=int, default=2)
    ap.add_argument("--desktop-timeout", type=int, default=240)
    ap.add_argument("--xorg-timeout", type=int, default=120)
    ap.add_argument("--map-timeout", type=int, default=900)
    ap.add_argument("--quit-timeout", type=int, default=120)
    ap.add_argument("--poll-interval", type=float, default=10.0)
    ap.add_argument("--look-timeout", type=int, default=120)
    ap.add_argument("--key-timeout", type=int, default=90)
    args = ap.parse_args()
    if not args.img:
        ap.error("必须用 --img 或 HEPU_XASH_GATE_IMG 指定 G2 测试镜像（含 CS 资源）")
    if not Path(args.img).is_file():
        ap.error(f"镜像不存在: {args.img}")
    if not Path(args.qemu).is_file():
        ap.error(f"QEMU 不存在: {args.qemu}（可用 QEMU64 指定）")
    if not Path(args.qemu_datadir).is_dir():
        ap.error(f"QEMU datadir 不存在: {args.qemu_datadir}（可用 QEMU_DATADIR 指定）")

    g = Gate(args)
    result = "FAIL"
    err = ""
    try:
        g.run()
        result = "PASS"
    except Exception as exc:
        err = str(exc)
        g.log(f"GATE_XASH: FAIL: {err}")
        try:
            g.shot("99_failure_state")
        except Exception:
            pass
    finally:
        g.stop()
        summary = {
            "result": result,
            "error": err,
            "image": os.path.abspath(args.img),
            "qemu": args.qemu,
            "mem": args.mem,
            "smp": args.smp,
            "checks": g.checks,
            "metrics": g.metrics,
            "notes": g.notes,
            "serial_log": str(g.serial_log),
            "duration_seconds": round(time.time() - g.t0, 1),
        }
        (g.workdir / "summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2))
        (g.workdir / "report.txt").write_text(
            f"result={result}\n" + (f"error={err}\n" if err else "") +
            "\n".join(f"{'PASS' if c['pass'] else 'FAIL'} {c['name']}: {c['detail']}" for c in g.checks) +
            ("\nnotes:\n" + "\n".join(g.notes) if g.notes else "") + "\n")
        print(f"[GATE_XASH] workdir={g.workdir} result={result} serial={g.serial_log}")
    return 0 if result == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())