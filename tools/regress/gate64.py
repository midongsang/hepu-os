#!/usr/bin/env python3
"""64 位运行时门禁控制器。

这是 P0-2 的“真运行”段：不再只 make 完就算通过，而是启动 QEMU，进入
64 位内核 shell / 用户 shell / 桌面，按真实输出判定。

两个模式：
  shell   经 COM1 进入 pre-desktop serial shell，跑 ls、fork/waitpid、
          用户 shell、外部 hello；覆盖 UP(-smp 1) 与 SMP2(-smp 2)。
  desktop 正常图形启动，确认桌面主循环和锁屏初始化真的跑起来。

只依赖标准库；由 tools/gate64.sh 调用。
"""
import argparse
import os
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
QEMU = os.environ.get("QEMU64", "qemu-system-x86_64")
DATADIR = os.environ.get("QEMU_DATADIR", "")
MODDIR = os.environ.get("QEMU_MODULE_DIR", "")

PROMPT = "hepu@os:~$"
USH_PROMPT = "ush$ "


class Serial:
    def __init__(self, path, server=True):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.time() + 10
        while True:
            try:
                self.sock.connect(path)
                break
            except (FileNotFoundError, ConnectionRefusedError):
                if time.time() > deadline:
                    raise RuntimeError("serial socket not ready: %s" % path)
                time.sleep(0.05)
        self.sock.settimeout(0.1)
        self.text = ""
        self.lock = threading.Lock()
        self.stop = False
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()

    def _read(self):
        while not self.stop:
            try:
                data = self.sock.recv(8192)
            except socket.timeout:
                continue
            except OSError:
                break
            if not data:
                break
            with self.lock:
                self.text += data.decode("utf-8", "replace")
                if len(self.text) > 4 * 1024 * 1024:
                    self.text = self.text[-2 * 1024 * 1024:]

    def send(self, data):
        if isinstance(data, str):
            data = data.encode()
        # serial.sock 的读线程在跑，但 QEMU 启动早期串口缓冲可能暂时不消费；
        # 单次 sendall 在 0.1s 超时下会误报“串口挂了”。按已发送偏移续传，最多重试 10s。
        deadline = time.time() + 10.0
        off = 0
        while off < len(data):
            try:
                off += self.sock.send(data[off:])
            except socket.timeout:
                if time.time() >= deadline:
                    raise
                time.sleep(0.05)

    def mark(self):
        with self.lock:
            return len(self.text)

    def since(self, mark):
        with self.lock:
            return self.text[mark:]

    def drain(self, quiet=0.4, limit=3.0):
        """等串口安静下来，丢掉启动期由连续回车刷出来的一串旧 prompt。"""
        start = time.time()
        last_len = -1
        last_change = time.time()
        while time.time() - start < limit:
            with self.lock:
                n = len(self.text)
            if n != last_len:
                last_len = n
                last_change = time.time()
            elif time.time() - last_change >= quiet:
                return
            time.sleep(0.05)

    def wait_for(self, needle, timeout=5.0, mark=None):
        end = time.time() + timeout
        while time.time() < end:
            body = self.since(mark) if mark is not None else self.text
            if needle in body:
                return body
            time.sleep(0.05)
        return None

    def close(self):
        self.stop = True
        try:
            self.sock.close()
        except OSError:
            pass


class Hmp:
    """QEMU monitor sendkey：只用于用户 shell（stdin 走 PS/2 键盘）。"""

    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.time() + 10
        while True:
            try:
                self.sock.connect(path)
                break
            except (FileNotFoundError, ConnectionRefusedError):
                if time.time() > deadline:
                    raise RuntimeError("monitor socket not ready: %s" % path)
                time.sleep(0.05)
        self.sock.settimeout(0.1)
        try:
            self.sock.recv(4096)  # banner
        except socket.timeout:
            pass

    def key(self, name, delay=0.12):
        self.sock.sendall(("sendkey %s\n" % name).encode())
        time.sleep(delay)

    def type(self, text):
        for ch in text:
            if ch == " ":
                self.key("spc")
            elif ch == "/":
                self.key("slash")
            elif ch == ".":
                self.key("dot")
            elif ch == "-":
                self.key("minus")
            elif ch.isalnum():
                self.key(ch)
            else:
                raise RuntimeError("unsupported HMP key: %r" % ch)
        self.key("ret")

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def short_sock(tag):
    """AF_UNIX 路径上限约 108 字节；发布门禁的 workdir 往往在深目录下。
    串口/监控 socket 统一放 /tmp，进程号保证同一时刻不撞名。"""
    path = "/tmp/hepu64-%s-%d.sock" % (tag, os.getpid())
    try:
        os.unlink(path)
    except FileNotFoundError:
        pass
    return path


def qemu_cmd(img, smp, serial_arg, monitor, log):
    cmd = [QEMU]
    if DATADIR:
        cmd += ["-L", DATADIR]
    cmd += [
        "-rtc", "base=localtime",
        "-drive", "format=raw,file=%s,file.locking=off,snapshot=on" % img,
        "-m", "1024",
        "-smp", str(smp),
        "-display", "none",
        "-vga", "std",
        "-monitor", "unix:%s,server=on,wait=off" % monitor,
        "-serial", serial_arg,
        "-nic", "none",
    ]
    return cmd


def boot_common(img, smp, workdir, serial_arg):
    mon = short_sock("mon")
    log = open(os.path.join(workdir, "qemu.log"), "wb")
    cmd = qemu_cmd(img, smp, serial_arg, mon, log)
    proc = subprocess.Popen(cmd, stdout=log, stderr=log, env=os.environ.copy())
    return proc, mon, log


def fail(msg, serial=None, log_path=None):
    print("GATE64: FAIL: " + msg)
    if serial is not None:
        print("---- serial tail ----")
        print(serial.text[-4000:])
    if log_path and os.path.exists(log_path):
        print("---- qemu tail ----")
        try:
            with open(log_path, "r", errors="replace") as f:
                print(f.read()[-2000:])
        except OSError:
            pass
    return 1


def qemu_thread_ticks(pid):
    """读取 QEMU 进程每个宿主线程的 utime+stime（clock ticks），用于 C2 vCPU 采样。
    键含 tid，避免宿主机把多个 vCPU 线程命名成同一个 comm 时被合并。"""
    out = {}
    try:
        for tid in os.listdir("/proc/%d/task" % pid):
            try:
                with open("/proc/%d/task/%s/stat" % (pid, tid), "r") as f:
                    raw = f.read()
                comm = raw[raw.find("(") + 1:raw.rfind(")")]
                rest = raw[raw.rfind(")") + 2:].split()
                ticks = int(rest[11]) + int(rest[12])
                out["%s:%s" % (tid, comm)] = ticks
            except (OSError, ValueError, IndexError):
                continue
    except OSError:
        pass
    return out


def run_shell(img, smp, workdir):
    sockpath = short_sock("ser")
    proc, mon, qlog = boot_common(img, smp, workdir,
                                  "unix:%s,server=on,wait=on" % sockpath)
    serial = None
    hmp = None
    try:
        serial = Serial(sockpath)
        # 在 UART 初始化之后、进桌面之前持续送 CR，制造 RX 字符让
        # kernel_main_64.c 的 pre-desktop serial shell 旁路命中。
        deadline = time.time() + 30
        entered = False
        while time.time() < deadline:
            serial.send("\r")
            time.sleep(0.08)
            if "[INIT] serial shell (pre-desktop) entered" in serial.text:
                entered = True
                break
        if not entered:
            return fail("serial shell bypass not entered", serial, qlog.name)
        if not serial.wait_for(PROMPT, 5):
            return fail("kernel shell prompt not found", serial, qlog.name)
        # 启动期为了命中 RX 发了一串 CR，shell 会留下多个旧 prompt；
        # 先等串口安静，后续命令只按 mark 之后的新 prompt 判定。
        serial.drain(quiet=0.5)

        def kcmd(cmd, timeout=8):
            m = serial.mark()
            # 启动期可能残留一个单字符命令/旧 prompt；先发前置空格（shell
            # 会跳过），并且等到“本命令回显 + 其后的 prompt”同时出现，
            # 不能只匹配更早的旧 prompt。
            serial.send(" " + cmd + "\r")
            end = time.time() + timeout
            while time.time() < end:
                body = serial.since(m)
                echo = body.rfind(cmd)
                if echo >= 0 and body.find(PROMPT, echo + len(cmd)) >= 0:
                    return body
                time.sleep(0.05)
            return None

        out = kcmd("ls /bin", 8)
        if out is None:
            return fail("kernel ls /bin timeout", serial, qlog.name)
        for name in ("shell.elf", "hello.elf", "forktest.elf"):
            if name not in out:
                return fail("kernel ls /bin missing %s" % name, serial, qlog.name)

        # P0-5: 内核 shell date 必须按真实 RTC 结构输出完整日期。
        out = kcmd("date", 8)
        if out is None or "20" not in out:
            return fail("kernel shell date failed", serial, qlog.name)

        # OPEN-06: 预桌面文本 shell 里 gui 尚未启动，必须保持 STUB。
        out = kcmd("service status gui", 8)
        if out is None or "gui  active  stub" not in out:
            return fail("gui should stay stub before desktop", serial, qlog.name)

        # 直接跑 forktest：父/子、阻塞 waitpid、退出码 7。UP 下这是
        # 之前会关中断自旋卡死的路径，必须真跑过。
        out = kcmd("exec /bin/forktest.elf", 20)
        if out is None:
            return fail("forktest timeout (waitpid likely stuck)", serial, qlog.name)
        for needle in (
            "=== fork test start ===",
            # SMP2 下父子两个核同时写 COM1，内核调试行会插进用户输出
            # （实测 "PARENT: fo[SYSCALL] ... rk returned"），不能按整行匹配。
            "PARENT: child pid=",
            # 同样会被 SMP 调试行截断（"PARENT: waitpid[APSCHED]..."），
            # 只要求父进程确实走到 waitpid 返回输出；返回码由 WAITPID: OK 断言。
            "PARENT: waitpid",
            "WAITPID: OK - child exit code 7 received",
            "=== fork test done ===",
        ):
            if needle not in out:
                return fail("forktest missing %r" % needle, serial, qlog.name)
        if smp >= 2 and "[FORKTRAMP] cpu=0x1" not in out:
            return fail("forktest child did not run on AP (no FORKTRAMP cpu=0x1)", serial, qlog.name)

        # P0-4: dup/dup2/dup3/fcntl 语义探针（没有 fork/wait，先于用户 shell）。
        out = kcmd("exec /bin/dup_test.elf", 20)
        if out is None:
            return fail("dup_test timeout", serial, qlog.name)
        if "[DUP] RESULT: PASS" not in out:
            return fail("dup_test failed", serial, qlog.name)

        # SYS-04b: link/readlink/mlock/madvise/sigprocmask/prlimit64 长尾探针。
        out = kcmd("exec /bin/sys04b_test.elf", 25)
        if out is None:
            return fail("sys04b_test timeout", serial, qlog.name)
        if "[SYS04B] RESULT: PASS" not in out:
            return fail("sys04b_test failed", serial, qlog.name)

        # P1-4: MADV_PAGEOUT 换出、缺页换入、mlock 锁定页不换出。
        out = kcmd("exec /bin/swap_test.elf", 25)
        if out is None:
            return fail("swap_test timeout", serial, qlog.name)
        if "[SWAP] RESULT: PASS" not in out:
            return fail("swap_test failed", serial, qlog.name)

        # VFS open/mount：ENOENT 不分配 fd、节点 ops、ext2 别名挂载/卸载。
        out = kcmd("exec /bin/vfs_test64.elf", 25)
        if out is None:
            return fail("vfs_test64 timeout", serial, qlog.name)
        if "[VFS] RESULT: PASS" not in out:
            return fail("vfs_test64 failed", serial, qlog.name)

        # P0-4: select 零超时与管道就绪探针（UP/SMP2 都跑）。
        out = kcmd("exec /bin/select_test.elf", 20)
        if out is None:
            return fail("select_test timeout", serial, qlog.name)
        if "[SELECT] RESULT: PASS" not in out:
            return fail("select_test failed", serial, qlog.name)

        # P0-5: Unix epoch / monotonic / clock_nanosleep（UP/SMP2 都跑）。
        out = kcmd("exec /bin/time_test.elf", 25)
        if out is None:
            return fail("time_test timeout", serial, qlog.name)
        if "[TIME] RESULT: PASS" not in out:
            return fail("time_test failed", serial, qlog.name)

        # P0-4b: sigaction + kill(self) + sa_restorer + rt_sigreturn（UP/SMP2 都跑）。
        out = kcmd("exec /bin/sig_test.elf", 20)
        if out is None:
            return fail("sig_test timeout", serial, qlog.name)
        if "[SIG] RESULT: PASS" not in out:
            return fail("sig_test failed", serial, qlog.name)
        with open(os.path.join(workdir, "sig-smp%d.txt" % smp), "w",
                  encoding="utf-8") as siglog:
            siglog.write(out)

        # SYS-06: fork 子进程独立 getpid + 父→子 SIGUSR1（UP/SMP2 都跑）。
        out = kcmd("exec /bin/fork_sig_test.elf", 25)
        if out is None:
            return fail("fork_sig_test timeout", serial, qlog.name)
        if "[FSIG] RESULT: PASS" not in out:
            return fail("fork_sig_test failed", serial, qlog.name)
        if smp >= 2 and "[FORKTRAMP] cpu=0x1" not in out:
            return fail("fork_sig_test child did not run on AP", serial, qlog.name)
        with open(os.path.join(workdir, "fork-sig-smp%d.txt" % smp), "w",
                  encoding="utf-8") as fsiglog:
            fsiglog.write(out)

        # SEC-02: fork 子进程 + 双进程各 6 条 clone 线程，SMP2 并发创建/回收。
        out = kcmd("exec /bin/clone_stress.elf", 35)
        if out is None:
            return fail("clone_stress timeout", serial, qlog.name)
        if "[CSTRESS] RESULT: PASS" not in out:
            return fail("clone_stress failed", serial, qlog.name)
        with open(os.path.join(workdir, "clone-stress-smp%d.txt" % smp), "w",
                  encoding="utf-8") as clog:
            clog.write(out)

        # C1: 64 位 futex 按线程阻塞（4×100k 互斥累计、condvar、WAIT/WAIT_BITSET
        # 超时、等待不阻塞兄弟、WAKE_BITSET 选择性唤醒），UP/SMP2 都跑。
        out = kcmd("exec /bin/m1_futex_stress.elf", 120)
        if out is None:
            return fail("futex_stress timeout", serial, qlog.name)
        if "[M1:futex] RESULT: PASS" not in out:
            return fail("futex_stress failed", serial, qlog.name)
        with open(os.path.join(workdir, "futex-stress-smp%d.txt" % smp), "w",
                  encoding="utf-8") as flog:
            flog.write(out)

        # M67 OPEN-06: 两个 fork 客户端并发走 residentd 的 64 位 IPC 邮箱。
        # residentd 需要 AP 用户态槽位，UP 无 AP 时明确跳过，不伪造结果。
        if smp >= 2:
            kcmd("service start residentd", 10)
            out = kcmd("exec /bin/ipc_client.elf", 45)
            if out is None:
                return fail("ipc_client timeout", serial, qlog.name)
            if "[IPC] RESULT: PASS" not in out:
                return fail("ipc_client failed", serial, qlog.name)
            with open(os.path.join(workdir, "ipc-client-smp%d.txt" % smp), "w",
                      encoding="utf-8") as ilog:
                ilog.write(out)

        # C2 spike: 两个自旋 pthread 是否分跑两核并完整退出。
        # UP 下走原有单核时间片轮转（无 runner）；SMP2 下内核把其中一条
        # READY 线程 offer 给 AP runner，并记录宿主 vCPU 线程 CPU 增量。
        before_ticks = qemu_thread_ticks(proc.pid)
        out = kcmd("exec /bin/m1_smp_spin.elf", 40)
        after_ticks = qemu_thread_ticks(proc.pid)
        if out is None:
            return fail("smp_spin timeout", serial, qlog.name)
        if "[M1:smp] RESULT: PASS" not in out:
            return fail("smp_spin failed", serial, qlog.name)
        if smp >= 2:
            if "[UTREMOTE] dispatch" not in out or "[UTREMOTE] exit" not in out:
                return fail("smp_spin missing remote dispatch/exit", serial, qlog.name)
        delta = []
        for key in set(before_ticks) | set(after_ticks):
            d = after_ticks.get(key, 0) - before_ticks.get(key, 0)
            if d > 0:
                delta.append((d, key))
        delta.sort(reverse=True)
        summer = " ".join("%s=%d" % (key, d) for d, key in delta[:8])
        with open(os.path.join(workdir, "smp-spin-smp%d.txt" % smp), "w",
                  encoding="utf-8") as slog:
            slog.write(out)
            slog.write("\n[HOST-VCPU-TICKS] " + summer + "\n")

        # C2 OPEN-C2-02: 任意文件名进程也可用远程 uthread（opt-in 移除）。
        out = kcmd("exec /bin/m1_generic_spin.elf", 40)
        if out is None:
            return fail("generic_spin timeout", serial, qlog.name)
        if "[M1:any] RESULT: PASS" not in out:
            return fail("generic_spin failed", serial, qlog.name)
        if smp >= 2:
            if "[UTREMOTE] dispatch" not in out or "[UTREMOTE] exit" not in out:
                return fail("generic_spin missing remote dispatch/exit (opt-in leak?)",
                            serial, qlog.name)
        with open(os.path.join(workdir, "generic-spin-smp%d.txt" % smp), "w",
                  encoding="utf-8") as gslog:
            gslog.write(out)

        # C2 OPEN-C2-02: 远程线程 futex 阻塞/唤醒/exit/clear_tid 生命周期。
        out = kcmd("exec /bin/m1_smp_spin_wait.elf", 40)
        if out is None:
            return fail("smp_spin_wait timeout", serial, qlog.name)
        if "[M1:smpwait] RESULT: PASS" not in out:
            return fail("smp_spin_wait failed", serial, qlog.name)
        if smp >= 2:
            if "[UTREMOTE] dispatch" not in out or "[UTREMOTE] exit" not in out:
                return fail("smp_spin_wait missing remote dispatch/exit", serial, qlog.name)
        with open(os.path.join(workdir, "smp-spin-wait-smp%d.txt" % smp), "w",
                  encoding="utf-8") as swlog:
            swlog.write(out)

        # C2 OPEN-C2-02: 跨 owner 共享 AP runner 与远程 futex 阻塞让出。
        out = kcmd("exec /bin/m1_smp_spin_multi.elf", 60)
        if out is None:
            return fail("smp_spin_multi timeout", serial, qlog.name)
        if "[M1:smpmulti] RESULT: PASS" not in out:
            return fail("smp_spin_multi failed", serial, qlog.name)
        if smp >= 2:
            owners = set(re.findall(r"\[UTREMOTE\](?: offer| dispatch)[^\n]*owner=(0x[0-9a-fA-F]+)", out))
            if "[UTREMOTE] yield" not in out or len(owners) < 2:
                return fail("smp_spin_multi missing cross-owner yield (owners=%d)" % len(owners),
                            serial, qlog.name)
            per_owner = {}
            for tid, ow in re.findall(r"\[UTREMOTE\] dispatch tid=(0x[0-9a-fA-F]+) owner=(0x[0-9a-fA-F]+)", out):
                per_owner.setdefault(ow, set()).add(tid)
            if len(per_owner) < 2 or any(len(v) < 2 for v in per_owner.values()):
                return fail("smp_spin_multi same-owner multi-remote missing: %r" % per_owner,
                            serial, qlog.name)
        with open(os.path.join(workdir, "smp-spin-multi-smp%d.txt" % smp), "w",
                  encoding="utf-8") as smlog:
            smlog.write(out)

        # C2 OPEN-C2-02: owner 主线程退出回收 AP 上 active 远程线程。
        out = kcmd("exec /bin/m1_smp_spin_orphan.elf", 30)
        if out is None:
            return fail("smp_spin_orphan timeout (owner exit/remote cancel stuck)",
                        serial, qlog.name)
        if "[M1:smpmulti] orphan owner-exit" not in out:
            return fail("smp_spin_orphan missing owner-exit marker", serial, qlog.name)
        if smp >= 2:
            if "[UTREMOTE] dispatch" not in out or "[UTREMOTE] cancel" not in out:
                return fail("smp_spin_orphan missing remote dispatch/cancel",
                            serial, qlog.name)
        with open(os.path.join(workdir, "smp-spin-orphan-smp%d.txt" % smp), "w",
                  encoding="utf-8") as solog:
            solog.write(out)

        # C2 OPEN-C2-02: owner 退出时远程线程在长内核 syscall（nanosleep）安全取消。
        out = kcmd("exec /bin/m1_smp_spin_sleep_cancel.elf", 30)
        if out is None:
            return fail("smp_spin_sleep_cancel timeout (kernel sleep cancel stuck)",
                        serial, qlog.name)
        if "[M1:sleepcancel] owner-exit" not in out:
            return fail("smp_spin_sleep_cancel missing owner-exit marker", serial, qlog.name)
        if "[UTREMOTE] cancel timeout" in out:
            return fail("smp_spin_sleep_cancel hit cancel timeout", serial, qlog.name)
        if smp >= 2:
            if "[UTREMOTE] dispatch" not in out or "[UTREMOTE] cancel-kernel" not in out:
                return fail("smp_spin_sleep_cancel missing remote dispatch/cancel-kernel",
                            serial, qlog.name)
        with open(os.path.join(workdir, "smp-spin-sleep-cancel-smp%d.txt" % smp), "w",
                  encoding="utf-8") as sclog:
            sclog.write(out)

        # C2 OPEN-C2-02: owner 退出时远程线程在非 sleep 阻塞 syscall（pipe read）安全取消。
        out = kcmd("exec /bin/m1_smp_spin_block_cancel.elf", 30)
        if out is None:
            return fail("smp_spin_block_cancel timeout (blocking read cancel stuck)",
                        serial, qlog.name)
        if "[UTREMOTE] cancel timeout" in out:
            return fail("smp_spin_block_cancel hit cancel timeout", serial, qlog.name)
        if smp >= 2:
            if "[M1:blockcancel] owner-exit" not in out:
                return fail("smp_spin_block_cancel missing owner-exit marker", serial, qlog.name)
            if "[UTREMOTE] dispatch" not in out or "[UTREMOTE] cancel-kernel" not in out:
                return fail("smp_spin_block_cancel missing remote dispatch/cancel-kernel",
                            serial, qlog.name)
        with open(os.path.join(workdir, "smp-spin-block-cancel-smp%d.txt" % smp), "w",
                  encoding="utf-8") as bclog:
            bclog.write(out)

        # C2 OPEN-C2-01: BSP/AP 并发 map/unmap/fault 与 TLB shootdown 压测。
        out = kcmd("exec /bin/m1_smp_spin_tlb.elf", 60)
        if out is None:
            return fail("smp_spin_tlb timeout (concurrent map/unmap/fault stuck)",
                        serial, qlog.name)
        if "[M1:smptlb] RESULT: PASS" not in out:
            return fail("smp_spin_tlb failed", serial, qlog.name)
        if "[TLB] WARN" in out:
            return fail("smp_spin_tlb saw TLB shootdown timeout", serial, qlog.name)
        if smp >= 2 and "[UTREMOTE] dispatch" not in out:
            return fail("smp_spin_tlb missing remote AP dispatch", serial, qlog.name)
        with open(os.path.join(workdir, "smp-spin-tlb-smp%d.txt" % smp), "w",
                  encoding="utf-8") as stlog:
            stlog.write(out)

        # C2 OPEN-C2-02: 父在 AP fork 子进程落到 BSP 并真正执行（不被迁回 AP）。
        out = kcmd("exec /bin/m1_smp_spin_fork_ap.elf", 45)
        if out is None:
            return fail("smp_spin_fork_ap timeout", serial, qlog.name)
        if "[M1:forkap] RESULT: PASS" not in out:
            return fail("smp_spin_fork_ap failed", serial, qlog.name)
        if "[M1:forkap] grandchild done" not in out:
            return fail("smp_spin_fork_ap missing grandchild run", serial, qlog.name)
        if smp >= 2 and "[FORKPLACE] parent_cpu=0x1 target_cpu=0x0" not in out:
            return fail("smp_spin_fork_ap missing AP->BSP placement", serial, qlog.name)
        with open(os.path.join(workdir, "smp-spin-fork-ap-smp%d.txt" % smp), "w",
                  encoding="utf-8") as sfalog:
            sfalog.write(out)

        # P0-4: wait4 在 UP 与 SMP2 都验。SMP2 同核阻塞时父进程会把
        # READY 子进程迁到另一颗在线 CPU；迁不动才保持自旋。
        out = kcmd("exec /bin/wait4_test.elf", 25)
        if out is None:
            return fail("wait4_test timeout (wait4 likely stuck)", serial, qlog.name)
        if "[WAIT4] RESULT: PASS" not in out:
            return fail("wait4_test failed", serial, qlog.name)

        # P0-1: socket fd 在 256..1023 高段，select/poll 必须能看见 socket 的
        # 可写/可读事件（Dillo/FLTK 事件循环依赖 1024-bit fd_set 与写就绪）。
        out = kcmd("exec /bin/netpoll_test64.elf", 25)
        if out is None:
            return fail("netpoll_test64 timeout", serial, qlog.name)
        if "[NETPOLL] RESULT: PASS" not in out:
            return fail("netpoll_test64 failed", serial, qlog.name)
        with open(os.path.join(workdir, "netpoll-smp%d.txt" % smp), "w",
                  encoding="utf-8") as nlog:
            nlog.write(out)

        # P0-2: BSD socket API 补全（shutdown / sockopt / accept4 / getsockname/peername）
        out = kcmd("exec /bin/sockopt_test64.elf", 30)
        if out is None:
            return fail("sockopt_test64 timeout", serial, qlog.name)
        if "[SOCKOPT] RESULT: PASS" not in out:
            return fail("sockopt_test64 failed", serial, qlog.name)
        with open(os.path.join(workdir, "sockopt-smp%d.txt" % smp), "w",
                  encoding="utf-8") as olog:
            olog.write(out)

        # P0-4: socket 失败路径 Linux errno 映射
        out = kcmd("exec /bin/errno_test64.elf", 30)
        if out is None:
            return fail("errno_test64 timeout", serial, qlog.name)
        if "[ERRNO] RESULT: PASS" not in out:
            return fail("errno_test64 failed", serial, qlog.name)
        with open(os.path.join(workdir, "errno-smp%d.txt" % smp), "w",
                  encoding="utf-8") as elog:
            elog.write(out)

        # P1-5: 64 位 KUnit 放在既有功能探针之后，避免 KUnit 的 socket/heap
        # 活动改变 swap_test 的页扫描前提。四组硬要求：
        # syscall / fs(VFS) / time & timer / socket，每组 >=3 用例；
        # 任何失败都要让 gate 失败，不能只看命令有没有回显。
        out = kcmd("ktest", 30)
        if out is None:
            return fail("ktest timeout", serial, qlog.name)
        for needle in (
            "[KTEST64] RESULT: PASS",
            "cases_failed=0",
            "[KUNIT] suite:  syscall",
            "[KUNIT] suite:  fs",
            "[KUNIT] suite:  time & timer",
            "[KUNIT] suite:  socket",
            "all tests passed",
        ):
            if needle not in out:
                return fail("ktest missing %r" % needle, serial, qlog.name)

        # 用户 shell：内核 shell 里 exec 后，stdin 走 PS/2，输出仍镜像 COM1。
        m = serial.mark()
        serial.send(" exec /bin/shell.elf\r")
        if not serial.wait_for(USH_PROMPT, 10, m):
            return fail("user shell prompt not found", serial, qlog.name)
        hmp = Hmp(mon)

        def ucmd(cmd, timeout=20, expect=USH_PROMPT):
            mm = serial.mark()
            hmp.type(cmd)
            body = serial.wait_for(expect, timeout, mm)
            return body

        out = ucmd("pid")
        if out is None or "PID:" not in out:
            return fail("user shell pid failed", serial, qlog.name)
        out = ucmd("time")
        if out is None or "Time:" not in out or "UTC" not in out:
            return fail("user shell time failed", serial, qlog.name)
        out = ucmd("date")
        if out is None or " UTC" not in out:
            return fail("user shell date failed", serial, qlog.name)
        out = ucmd("ls")
        if out is None or "bin/" not in out:
            return fail("user shell ls failed", serial, qlog.name)

        # 外部命令：fork + SYS_EXECVE + waitpid。P0-3 前这里会打印
        # Command not found: hello；修好后必须真跑起 hello.elf。
        out = ucmd("hello", 25)
        if out is None:
            return fail("external hello timeout (execve/waitpid stuck)",
                        serial, qlog.name)
        if "Command not found" in out:
            return fail("SYS_EXECVE still a stub: Command not found", serial, qlog.name)
        if "Hello World from ELF64 user space!" not in out:
            return fail("external hello produced no expected output", serial, qlog.name)

        # exit 必须从用户 shell 回到内核 shell，而不是把整机留在 ring3。
        # exit 之后不会再有用户 shell 提示符，等内核 shell 的 prompt。
        out = ucmd("exit", 10, expect=PROMPT)
        if out is None or "Goodbye!" not in out:
            return fail("user shell exit failed", serial, qlog.name)
        if not serial.wait_for(PROMPT, 10):
            return fail("kernel shell did not resume after user shell exit",
                        serial, qlog.name)
        print("GATE64-SHELL smp=%d: PASS" % smp)
        return 0
    finally:
        try:
            if serial is not None:
                with open(os.path.join(workdir, "serial-full.txt"), "w",
                          encoding="utf-8", errors="replace") as sf:
                    sf.write(serial.text)
        except OSError:
            pass
        if hmp:
            hmp.close()
        if serial:
            serial.close()
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        qlog.close()


def run_desktop(img, smp, workdir):
    sockpath = short_sock("ser")
    ser = os.path.join(workdir, "desktop.ser")
    proc, mon, qlog = boot_common(img, smp, workdir,
                                  "unix:%s,server=on,wait=on" % sockpath)
    serial = None
    try:
        # P2 起默认桌面是 ring3 的 /bin/udesk64.elf，desk_start 会一直阻塞在
        # hepu_exec，直到用户桌面退出才返回；因此不能再等 hpdesk 的
        # “Desktop running” 标记。两种合法启动路径都接受：
        #   1) 用户桌面：UDESK 取得前台并进入主循环；
        #   2) hpdesk：用户桌面缺失/失败时回退，走旧标记。
        # 两者都要求桌面初始化完成，避免只看内核启动成功就放行。
        #
        # 串口用 socket 而不是 file：file 后端在宿主 I/O 回写抖动时会把
        # QEMU 主循环堵在 write() 上，guest 的 8250 THRE 永远不空，内核
        # 就停在下一次 vga_puts 的串口等待里（表现为启动随机卡死）。
        # socket + 后台读线程持续抽走数据，guest 不再被宿主磁盘拖住。
        serial = Serial(sockpath)
        deadline = time.time() + 90
        text = ""
        udesk_ready = False
        while time.time() < deadline:
            text = serial.text
            if "[UDESK] main loop alive, input active" in text:
                udesk_ready = True
                break
            if "[DESKTOP64] Desktop running with mouse support" in text:
                break
            time.sleep(0.2)
        # gui 服务在桌面事件循环入口升级，串口可能比 Desktop running 晚一拍。
        time.sleep(0.8)
        text = serial.text
        with open(ser, "w", encoding="utf-8") as f:
            f.write(text)
        if "[UDESK] main loop alive, input active" in text:
            udesk_ready = True
        if udesk_ready:
            needles = (
                "[UDESK] start: 64-bit user desktop",
                "[UDESK] fb_desc ok",
                "[UDESK] fb_acquire ok, owner=this pid",
                "[UDESK] main loop alive, input active",
            )
        else:
            needles = (
                "[DESKTOP64] Desktop running with mouse support",
                "[Hepu Desktop] booting to lock screen",
                "[Hepu Desktop] Initialized",
                "[SERVICES] gui active healthy",
            )
        for needle in needles:
            if needle not in text:
                print("GATE64: FAIL: desktop marker missing %r" % needle)
                print(text[-4000:])
                return 1
        if "PANIC" in text or "EXCEPTION" in text:
            print("GATE64: FAIL: desktop boot panic")
            print(text[-4000:])
            return 1
        print("GATE64-DESKTOP smp=%d: PASS" % smp)
        return 0
    finally:
        if serial is not None:
            serial.close()
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        qlog.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", choices=("shell", "desktop"), required=True)
    ap.add_argument("--smp", type=int, default=1)
    ap.add_argument("--img", required=True)
    ap.add_argument("--workdir", required=True)
    args = ap.parse_args()
    os.makedirs(args.workdir, exist_ok=True)
    if args.mode == "shell":
        return run_shell(os.path.abspath(args.img), args.smp, args.workdir)
    return run_desktop(os.path.abspath(args.img), args.smp, args.workdir)


if __name__ == "__main__":
    sys.exit(main())
