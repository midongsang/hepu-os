#!/usr/bin/env python3
"""UEFI 发布镜像冷启动门禁。

从干净的 OVMF 变量存储启动真实发布镜像，必须进入 64 位图形桌面；
用于发布前验证 BIOS+UEFI 双镜像里的 UEFI 路径，而不是只看构建成功。
"""
import argparse
import os
import subprocess
import sys
import time

MARKERS = (
    "[DESKTOP64] Desktop initialized",
)
# 64 位默认桌面已经切到 ring3 udesk；hpdesk 仍保留为回退。
# 任一套完整出现都算进了图形桌面，不能只认旧 hpdesk 标记。
DESKTOP_MARKERS = (
    ("[UDESK] start: 64-bit user desktop", "[UDESK] main loop alive, input active"),
    ("[DESKTOP64] Desktop running with mouse support",
     "[Hepu Desktop] booting to lock screen",
     "[Hepu Desktop] Initialized",
     "[SERVICES] gui active healthy"),
)


def desktop_ok(text):
    return any(all(m in text for m in group) for group in DESKTOP_MARKERS)


def read_text(path):
    try:
        with open(path, "r", errors="replace") as f:
            return f.read()
    except FileNotFoundError:
        return ""


def run_once(args, run_no):
    run_dir = os.path.join(args.workdir, "run-%d" % run_no)
    os.makedirs(run_dir, exist_ok=True)

    code = args.ovmf_code
    vars_template = args.ovmf_vars_template
    qemu = args.qemu
    datadir = args.datadir

    for label, path in (("OVMF_CODE", code), ("OVMF_VARS", vars_template)):
        if not os.path.exists(path):
            print("RELEASE-UEFI: FAIL: %s not found: %s" % (label, path))
            return 1

    vars_path = os.path.join(run_dir, "OVMF_VARS.fd")
    # OVMF 接受全零变量存储并自行初始化；这保证每次都是“新机器”状态，
    # 不会继承上一次测试留下的 HepuBootDefaultMode / 失败计数。
    with open(vars_path, "wb") as f:
        f.write(b"\0" * os.path.getsize(vars_template))

    serial_path = os.path.join(run_dir, "serial.log")
    if os.path.exists(serial_path):
        os.remove(serial_path)
    qemu_log_path = os.path.join(run_dir, "qemu.log")
    qemu_log = open(qemu_log_path, "wb")

    cmd = [qemu]
    if datadir:
        cmd += ["-L", datadir]
    cmd += [
        "-rtc", "base=localtime",
        "-drive", "if=pflash,format=raw,readonly=on,file=" + code,
        "-drive", "if=pflash,format=raw,file=" + vars_path,
        "-drive", "format=raw,file=%s,file.locking=off,snapshot=on" % args.img,
        "-m", "1024",
        "-smp", "2",
        "-display", "none",
        "-vga", "std",
        "-serial", "file:" + serial_path,
        "-monitor", "none",
        "-nic", "none",
    ]

    proc = subprocess.Popen(cmd, stdout=qemu_log, stderr=qemu_log, env=os.environ.copy())
    deadline = time.time() + args.timeout
    text = ""
    try:
        while time.time() < deadline:
            text = read_text(serial_path)
            if all(m in text for m in MARKERS) and desktop_ok(text):
                break
            if proc.poll() is not None:
                break
            time.sleep(0.5)
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
        qemu_log.close()

    text = read_text(serial_path)
    with open(os.path.join(run_dir, "serial-full.txt"), "w", encoding="utf-8",
              errors="replace") as f:
        f.write(text)

    missing = [m for m in MARKERS if m not in text]
    has_desktop = desktop_ok(text)
    if not has_desktop:
        missing.append("desktop marker set (udesk or hpdesk)")
    graphical = "Mode: 64-bit x86_64" in text and \
                "protection: terminal only, graphics disabled" not in text
    panic = "PANIC" in text or "EXCEPTION" in text

    print("RELEASE-UEFI run %d: bytes=%d desktop=%s graphical=%s panic=%s" %
          (run_no, len(text),
           "udesk" if "[UDESK] main loop alive" in text else "hpdesk",
           graphical, panic))
    if missing or not graphical or panic:
        for m in missing:
            print("RELEASE-UEFI: FAIL: missing marker %r" % m)
        if not graphical:
            print("RELEASE-UEFI: FAIL: did not start 64-bit graphical mode")
        if panic:
            print("RELEASE-UEFI: FAIL: panic/exception in serial")
        print("---- serial tail ----")
        print(text[-3000:])
        return 1
    print("RELEASE-UEFI run %d: PASS" % run_no)
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True, help="UEFI release image")
    ap.add_argument("--workdir", required=True)
    ap.add_argument("--runs", type=int, default=1)
    ap.add_argument("--timeout", type=int, default=120)
    ap.add_argument("--qemu", default=os.environ.get("QEMU64", "qemu-system-x86_64"))
    ap.add_argument("--datadir", default=os.environ.get("QEMU_DATADIR", ""))
    ap.add_argument("--ovmf-code", default=os.environ.get("OVMF_CODE", ""))
    ap.add_argument("--ovmf-vars-template",
                    default=os.environ.get("OVMF_VARS", ""))
    args = ap.parse_args()

    if not args.ovmf_code or not args.ovmf_vars_template:
        print("RELEASE-UEFI: FAIL: set --ovmf-code/--ovmf-vars-template "
              "or OVMF_CODE/OVMF_VARS")
        return 1
    if args.runs < 1:
        print("RELEASE-UEFI: FAIL: --runs must be >= 1")
        return 1

    rc = 0
    for i in range(1, args.runs + 1):
        if run_once(args, i) != 0:
            rc = 1
    if rc == 0:
        print("RELEASE-UEFI: PASS (%d/%d clean-vars boots)" % (args.runs, args.runs))
    else:
        print("RELEASE-UEFI: FAIL")
    return rc


if __name__ == "__main__":
    sys.exit(main())
