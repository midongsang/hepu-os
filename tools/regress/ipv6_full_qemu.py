#!/usr/bin/env python3
"""P1-1 IPv6 协议完整性门禁：DAD / MLDv2 / Redirect / 64KB 重组 / RA 生命周期与 RDNSS。

通过 QEMU e1000 + -netdev socket,udp 在二层注入/抓取以太帧，真实驱动
HepuOS 64 位网络栈，不依赖宿主网络栈。三种场景：
  success    : DAD 通过、MLDv2 查询响应、RA/前缀/RDNSS、Redirect、64KB 分片重组、
               前缀 preferred/valid 过期、RDNSS 删除、默认路由器过期
  dup-ll     : 链路本地 DAD 收到冲突 NA -> duplicate，不发 MLD
  dup-global : 全局地址 DAD 收到冲突 NA -> duplicate，ping6 拒绝发送
"""
import os, sys, time, socket, struct, subprocess, tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "regress"))
import gate64

QEMU = os.environ.get("QEMU64", "qemu-system-x86_64")
DATADIR = os.environ.get("QEMU_DATADIR", "")
MODDIR = os.environ.get("QEMU_MODULE_DIR", "")
for k, v in (("QEMU_MODULE_DIR", MODDIR),):
    if v:
        os.environ[k] = v

GUEST_MAC = bytes.fromhex("525400aabb01")
ROUTER_MAC = bytes.fromhex("525400aabbfe")
ROGUE_MAC = bytes.fromhex("525400aabb99")
CONFLICT_LL_MAC = bytes.fromhex("525400aabbee")
REDIRECT_MAC = bytes.fromhex("525400aabb02")

GUEST_LL = socket.inet_pton(socket.AF_INET6, "fe80::5054:ff:feaa:bb01")
GUEST_LL_TXT = "fe80:0:0:0:5054:ff:feaa:bb01"
ROUTER_LL = socket.inet_pton(socket.AF_INET6, "fe80::5054:ff:feaa:bbfe")
ROUTER_LL_TXT = "fe80:0:0:0:5054:ff:feaa:bbfe"
ROGUE_LL = socket.inet_pton(socket.AF_INET6, "fe80::5054:ff:feaa:bb99")
TARGET_LL = socket.inet_pton(socket.AF_INET6, "fe80::5054:ff:feaa:bb02")
TARGET_LL_TXT = "fe80:0:0:0:5054:ff:feaa:bb02"
CONFLICT_LL = socket.inet_pton(socket.AF_INET6, "fe80::5054:ff:feaa:bbee")
PREFIX1 = socket.inet_pton(socket.AF_INET6, "2001:db8:1::")
GUEST_GLOBAL = socket.inet_pton(socket.AF_INET6, "2001:db8:1::5054:ff:feaa:bb01")
GUEST_GLOBAL_TXT = "2001:db8:1:0:5054:ff:feaa:bb01"
PERFIX_SOL = socket.inet_pton(socket.AF_INET6, "2001:db8:1::5054:ff:feaa:bb01")
RDNSS_ADDR = socket.inet_pton(socket.AF_INET6, "2001:db8:1::53")
RDNSS_TXT = "2001:db8:1:0:0:0:0:53"
DEAD_DST = socket.inet_pton(socket.AF_INET6, "2001:db8:dead::1")
DEAD_DST_TXT = "2001:db8:dead:0:0:0:0:1"
ALL_NODES = socket.inet_pton(socket.AF_INET6, "ff02::1")
ALL_MLD2 = socket.inet_pton(socket.AF_INET6, "ff02::16")
ALL_ROUTERS = socket.inet_pton(socket.AF_INET6, "ff02::2")
SOL_GUEST_LL = socket.inet_pton(socket.AF_INET6, "ff02::1:ffaa:bb01")


def csum(data):
    if len(data) % 2:
        data += b"\0"
    s = 0
    for i in range(0, len(data), 2):
        s += (data[i] << 8) | data[i + 1]
    while s >> 16:
        s = (s & 0xffff) + (s >> 16)
    return (~s) & 0xffff


def upper_csum(src, dst, proto, payload):
    pseudo = src + dst + struct.pack(">I", len(payload)) + b"\0\0\0" + bytes([proto])
    return csum(pseudo + payload)


def icmp_frame(dst_mac, src_mac, src_ip, dst_ip, icmp, hop=255):
    icmp = bytearray(icmp)
    struct.pack_into(">H", icmp, 2, upper_csum(src_ip, dst_ip, 58, bytes(icmp)))
    ip6 = (b"\x60\x00\x00\x00" + struct.pack(">H", len(icmp)) + bytes([58, hop]) +
           src_ip + dst_ip)
    return dst_mac + src_mac + b"\x86\xdd" + ip6 + bytes(icmp)


def icmp_hbh_frame(dst_mac, src_mac, src_ip, dst_ip, icmp, hop=1):
    icmp = bytearray(icmp)
    struct.pack_into(">H", icmp, 2, upper_csum(src_ip, dst_ip, 58, bytes(icmp)))
    hbh = bytes([58, 0, 5, 2, 0, 0, 1, 0])  # next=ICMPv6, Router Alert(0)
    payload = hbh + bytes(icmp)
    ip6 = (b"\x60\x00\x00\x00" + struct.pack(">H", len(payload)) + bytes([0, hop]) +
           src_ip + dst_ip)
    return dst_mac + src_mac + b"\x86\xdd" + ip6 + payload


def ra_frame(src_ip, dst_ip, dst_mac, router_life=1800, prefix=PREFIX1,
             valid=86400, pref=14400, rdnss=None, rdnss_life=0):
    ra = bytearray(16)
    ra[0] = 134
    ra[1] = 0
    ra[4] = 64
    ra[5] = 0
    struct.pack_into(">H", ra, 6, router_life)
    opt = bytes([1, 1]) + ROUTER_MAC
    pio = bytes([3, 4, 64, 0xC0]) + struct.pack(">II", valid, pref) + b"\0\0\0\0" + prefix
    body = bytes(ra) + opt + pio
    if rdnss is not None:
        rd = bytes([25, 3, 0, 0]) + struct.pack(">I", rdnss_life) + rdnss
        body += rd
    return icmp_frame(dst_mac, ROUTER_MAC, src_ip, dst_ip, body, hop=255)


def na_conflict_frame(target, src_ip=CONFLICT_LL, src_mac=CONFLICT_LL_MAC):
    na = bytearray(32)
    na[0] = 136
    na[1] = 0
    struct.pack_into(">I", na, 4, 0x20000000)  # Override
    na[8:24] = target
    na[24] = 2; na[25] = 1; na[26:32] = src_mac
    return icmp_frame(bytes.fromhex("333300000001"), src_mac, src_ip, ALL_NODES, na, hop=255)


def redirect_frame(src_ip, src_mac, dst_ip, target, target_mac, dst=DEAD_DST):
    rd = bytearray(40)
    rd[0] = 137
    rd[1] = 0
    rd[8:24] = target
    rd[24:40] = dst
    rd += bytes([2, 1]) + target_mac
    return icmp_frame(GUEST_MAC, src_mac, src_ip, dst_ip, rd, hop=255)


def mld_query_frame(group, src_ip=ROUTER_LL, dst_ip=ALL_NODES, dst_mac=bytes.fromhex("333300000001")):
    q = bytearray(24)
    q[0] = 130
    q[1] = 0
    struct.pack_into(">H", q, 4, 0)  # max resp code
    q[8:24] = group
    return icmp_hbh_frame(dst_mac, ROUTER_MAC, src_ip, dst_ip, q, hop=1)


def echo_request_frame(src_ip, dst_ip, ident=0x4142, seq=1, size=16):
    total = 8 + size
    ic = bytearray(total)
    ic[0] = 128
    struct.pack_into(">HH", ic, 4, ident, seq)
    for i in range(size):
        ic[8 + i] = (i * 31 + 7) & 0xff
    return ic, bytes(ic)


def parse_frame(f):
    if len(f) < 14 + 40 or f[12:14] != b"\x86\xdd":
        return None
    ip = f[14:]
    if ip[0] >> 4 != 6:
        return None
    plen = struct.unpack(">H", ip[4:6])[0]
    if 14 + 40 + plen > len(f):
        return None
    src = ip[8:24]; dst = ip[24:40]
    nxt = ip[6]
    raw = ip[40:40 + plen]
    cur = raw
    exts = []
    frag = None
    while nxt in (0, 43, 60, 44):
        if nxt == 44:
            if len(cur) < 8:
                break
            frag = cur[:8]
            nxt = cur[0]
            cur = cur[8:]
            break
        if len(cur) < 8:
            break
        hlen = (cur[1] + 1) * 8
        exts.append((nxt, cur[:hlen]))
        nxt = cur[0]
        cur = cur[hlen:]
    return {
        "dst_mac": f[0:6], "src_mac": f[6:12],
        "src": src, "dst": dst, "hop": ip[7],
        "next": nxt, "payload": cur, "exts": exts, "frag": frag,
    }


def is_dad_ns(p, target):
    if not (p is not None and p["next"] == 58 and p["src"] == b"\0" * 16 and
            len(p["payload"]) >= 24 and p["payload"][0] == 135 and
            p["payload"][8:24] == target):
        return False
    sol = bytearray(16)
    sol[0] = 0xff; sol[1] = 0x02; sol[11] = 0x01; sol[12] = 0xff
    sol[13:16] = target[13:16]
    return p["dst"] == bytes(sol)

def parse_mld_report(p):
    if p is None or p["next"] != 58 or len(p["payload"]) < 8 or p["payload"][0] != 143:
        return None
    ic = p["payload"]
    n = struct.unpack(">H", ic[6:8])[0]
    off = 8
    recs = []
    for _ in range(n):
        if off + 24 > len(ic):
            return None
        recs.append(ic[off + 4:off + 20])
        off += 24
    return recs


class Wire:
    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.port = self.sock.getsockname()[1]
        tmp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        tmp.bind(("127.0.0.1", 0))
        self.lport = tmp.getsockname()[1]
        tmp.close()
        self.sock.settimeout(0.0)
        self.history = []

    def send(self, frame):
        self.sock.sendto(frame, ("127.0.0.1", self.lport))

    def drain(self, wait=0.0):
        out = []
        end = time.time() + wait
        while True:
            try:
                d, _ = self.sock.recvfrom(65535)
                out.append(d)
            except (BlockingIOError, socket.timeout):
                if time.time() >= end:
                    break
                time.sleep(0.005)
        self.history.extend(out)
        return out

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


class Ctx:
    def __init__(self, img, workdir, mode):
        self.img = img
        self.workdir = workdir
        self.mode = mode
        self.wire = Wire()
        self.proc = None
        self.ser = None
        self.serial_path = os.path.join(workdir, "%s-serial.sock" % mode)
        self.mon_path = os.path.join(workdir, "%s-monitor.sock" % mode)
        for p in (self.serial_path, self.mon_path):
            if os.path.exists(p):
                os.unlink(p)
        self.qlog = open(os.path.join(workdir, "%s-qemu.log" % mode), "wb")
        self.checks = []
        self.frames = []

    def start(self):
        cmd = [QEMU, "-L", DATADIR, "-rtc", "base=localtime",
               "-drive", "format=raw,file=%s,file.locking=off,snapshot=on" % self.img,
               "-m", "1024", "-smp", "1", "-display", "none", "-vga", "std",
               "-monitor", "unix:%s,server=on,wait=off" % self.mon_path,
               "-serial", "unix:%s,server=on,wait=on" % self.serial_path,
               "-netdev", "socket,id=n1,udp=127.0.0.1:%d,localaddr=127.0.0.1:%d" % (self.wire.port, self.wire.lport),
               "-device", "e1000,netdev=n1,mac=52:54:00:aa:bb:01"]
        self.proc = subprocess.Popen(cmd, stdout=self.qlog, stderr=subprocess.STDOUT, env=os.environ.copy())
        self.ser = gate64.Serial(self.serial_path)

    def drain(self, wait=0.0):
        self.frames.extend(self.wire.drain(wait))

    def wait_prompt(self, timeout=40, on_frame=None):
        t0 = time.time()
        last_send = 0
        while time.time() - t0 < timeout:
            if time.time() - last_send > 0.08:
                self.ser.send("\r")
                last_send = time.time()
            for f in self.wire.drain(0.0):
                self.frames.append(f)
                if on_frame:
                    on_frame(f)
            if gate64.PROMPT in self.ser.text:
                self.drain(0.05)
                return True
            time.sleep(0.01)
        return False

    def cmd(self, c, timeout=8.0):
        m = self.ser.mark()
        self.ser.send(c + "\r")
        end = time.time() + timeout
        while time.time() < end:
            if gate64.PROMPT in self.ser.since(m):
                break
            time.sleep(0.03)
        self.drain(0.03)
        return self.ser.since(m)

    def check(self, cond, label, detail=""):
        self.checks.append((bool(cond), label))
        line = ("PASS" if cond else "FAIL") + " " + label + ((" :: " + detail) if detail and not cond else "")
        print("  " + line, flush=True)
        if not cond:
            raise AssertionError(line)

    def tail(self, n=60):
        return "\n".join(self.ser.text.splitlines()[-n:])

    def stop(self):
        try:
            if self.ser:
                open(os.path.join(self.workdir, self.mode + "-serial-fail.txt"), "w").write(self.ser.text)
                self.ser.stop = True
                self.ser.close()
        except Exception:
            pass
        try:
            if self.proc:
                self.proc.kill()
                self.proc.wait(timeout=5)
        except Exception:
            pass
        self.qlog.close()
        self.wire.close()


def start_ctx(img, workdir, mode):
    c = Ctx(img, workdir, mode)
    c.start()
    return c


def run_success(img, workdir):
    print("[mode success]", flush=True)
    c = start_ctx(img, workdir, "success")
    try:
        ok = c.wait_prompt(40)
        c.check(ok, "serial shell prompt reached", c.tail())
        time.sleep(2.3)
        c.drain(0.1)
        # 初次 ipv6 状态
        out = c.cmd("ipv6")
        c.check(GUEST_LL_TXT + "/64 [valid]" in out, "link-local DAD valid shown", out)
        c.check("ipv6 reasm:" in out and "ok=0 fail=0 last=0" in out, "initial reasm stats zero", out)
        # 抓取 DAD NS / MLDv2 report / RS
        parsed = [parse_frame(f) for f in c.frames]
        dad_ll = [p for p in parsed if is_dad_ns(p, GUEST_LL)]
        c.check(len(dad_ll) >= 1, "captured DAD NS src=:: target=link-local")
        c.check(any(p["dst"][0:2] == b"\xff\x02" and p["dst"][15] == 2 for p in parsed if p and p["src"] == b"\0" * 16),
                "captured RS src=:: to ff02::2")
        mlds = [parse_mld_report(p) for p in parsed]
        mlds = [r for r in mlds if r is not None]
        c.check(any(ALL_NODES in r and SOL_GUEST_LL in r for r in mlds),
                "unsolicited MLDv2 report after LL DAD valid")
        mld_frame_ok = False
        for i, p in enumerate(parsed):
            if parse_mld_report(p) is not None:
                hbhs = [e for (t, e) in p["exts"] if t == 0]
                if p["dst"] == ALL_MLD2 and hbhs and hbhs[0][2] == 5 and hbhs[0][3] == 2:
                    mld_frame_ok = True
        c.check(mld_frame_ok, "MLDv2 report to ff02::16 carries HBH Router Alert")
        c.check("[IPV6] DAD valid " + GUEST_LL_TXT + " (link-local)" in c.ser.text,
                "serial log DAD valid link-local")

        # MLD general query -> response
        before = len(c.frames)
        c.wire.send(mld_query_frame(bytes(16)))
        time.sleep(0.7); c.drain(0.1)
        new_parsed = [parse_frame(f) for f in c.frames[before:]]
        new_mld = [parse_mld_report(p) for p in new_parsed if p]
        new_mld = [r for r in new_mld if r is not None]
        c.check(any(ALL_NODES in r and SOL_GUEST_LL in r for r in new_mld),
                "MLDv2 general query answered with all-nodes+solicited group")
        c.check("[IPV6] MLDv2 report groups=2" in c.ser.text, "serial log MLDv2 report groups=2")

        # MLD specific query for joined group
        before = len(c.frames)
        c.wire.send(mld_query_frame(SOL_GUEST_LL))
        time.sleep(0.7); c.drain(0.1)
        new_parsed = [parse_frame(f) for f in c.frames[before:]]
        new_mld = [parse_mld_report(p) for p in new_parsed if p]
        new_mld = [r for r in new_mld if r is not None]
        c.check(any(r == [SOL_GUEST_LL] for r in new_mld),
                "MLDv2 group-specific query answered with one record")

        # MLD specific query for unjoined group -> no response
        before = len(c.frames)
        unjoined = socket.inet_pton(socket.AF_INET6, "ff02::1:ff99:9999")
        c.wire.send(mld_query_frame(unjoined))
        time.sleep(0.6); c.drain(0.1)
        new_parsed = [parse_frame(f) for f in c.frames[before:]]
        c.check(not any(parse_mld_report(p) is not None for p in new_parsed if p),
                "MLDv2 unjoined group query silent")

        # RA with PIO + RDNSS -> tentative -> DAD -> valid
        mark = len(c.ser.text)
        before = len(c.frames)
        c.wire.send(ra_frame(ROUTER_LL, GUEST_LL, GUEST_MAC, router_life=1800,
                             prefix=PREFIX1, valid=86400, pref=14400,
                             rdnss=RDNSS_ADDR, rdnss_life=1200))
        time.sleep(0.4); c.drain(0.05)
        new_parsed = [parse_frame(f) for f in c.frames[before:]]
        c.check(any(is_dad_ns(p, GUEST_GLOBAL) for p in new_parsed if p),
                "RA triggers DAD NS src=:: target=global")
        time.sleep(2.2)
        out = c.cmd("ipv6")
        c.check(GUEST_GLOBAL_TXT + "/64 [valid]" in out, "global address valid after DAD", out)
        c.check("ipv6 dns:        " + RDNSS_TXT + " (lifetime=" in out, "RDNSS shown", out)
        c.check("ipv6 router:     " + ROUTER_LL_TXT in out, "default router shown", out)
        import re
        mv = re.search(r"valid=(\d+) preferred=(\d+)", out)
        c.check(bool(mv) and 80000 < int(mv.group(1)) <= 86400 and 3000 < int(mv.group(2)) <= 14400,
                "RA prefix valid/preferred lifetimes counted down", out)
        md = re.search(r"ipv6 dns:\s+\S+ \(lifetime=(\d+)\)", out)
        c.check(bool(md) and 1000 <= int(md.group(1)) <= 1200, "RDNSS lifetime countdown", out)
        log = c.ser.text[mark:]
        c.check("[IPV6] SLAAC tentative " + GUEST_GLOBAL_TXT + "/64" in log, "serial log SLAAC tentative")
        c.check("[IPV6] DAD probe " + GUEST_GLOBAL_TXT + " (global)" in log, "serial log DAD probe global")
        c.check("[IPV6] DAD valid " + GUEST_GLOBAL_TXT + " (global)" in log, "serial log DAD valid global")
        c.check("[IPV6] SLAAC address valid " + GUEST_GLOBAL_TXT + "/64" in log, "serial log SLAAC valid")
        c.check("[IPV6] RDNSS " + RDNSS_TXT + " life=1200" in log, "serial log RDNSS option parsed")

        # Redirect: rogue source ignored, router source accepted
        bad = redirect_frame(ROGUE_LL, ROGUE_MAC, GUEST_LL, TARGET_LL, REDIRECT_MAC)
        mark = len(c.ser.text)
        c.wire.send(bad); time.sleep(0.4); c.drain(0.05)
        out = c.cmd("ipv6")
        c.check("ipv6 redirect:   (none)" in out, "redirect from non-router ignored", out)
        c.check("[IPV6] redirect " + DEAD_DST_TXT not in c.ser.text[mark:],
                "no redirect log for rogue source")
        good = redirect_frame(ROUTER_LL, ROUTER_MAC, GUEST_LL, TARGET_LL, REDIRECT_MAC)
        mark = len(c.ser.text)
        c.wire.send(good); time.sleep(0.4); c.drain(0.05)
        out = c.cmd("ipv6")
        c.check("ipv6 redirect:   " + DEAD_DST_TXT + " via " + TARGET_LL_TXT in out,
                "valid redirect cached and shown", out)
        c.check("[IPV6] redirect " + DEAD_DST_TXT + " via " + TARGET_LL_TXT in c.ser.text[mark:],
                "serial log valid redirect")

        # ping6 off-link uses redirect target MAC instead of default router
        before = len(c.frames)
        out = c.cmd("ping6 2001:db8:dead::1", timeout=7)
        c.check("ping6: timeout" in out, "ping6 off-link waits timeout (no reply injected)", out)
        c.drain(0.1)
        echoed = []
        for f in c.frames[before:]:
            p = parse_frame(f)
            if p and p["dst"] == DEAD_DST and p["next"] == 58 and len(p["payload"]) >= 8 and p["payload"][0] == 128:
                echoed.append(p)
        c.check(len(echoed) >= 1 and echoed[0]["dst_mac"] == REDIRECT_MAC,
                "ping6 next-hop MAC follows redirect target", str(echoed[:1]))

        # 64KB IPv6 fragmentation reassembly via ICMPv6 Echo Request
        size = 65504
        icmp_hdr, icmp_full = echo_request_frame(ROUTER_LL, GUEST_GLOBAL, ident=0x4142, seq=1, size=size)
        full = bytearray(8 + size)
        full[0] = 128
        struct.pack_into(">HH", full, 4, 0x4142, 1)
        full[8:] = icmp_full[8:]
        struct.pack_into(">H", full, 2, upper_csum(ROUTER_LL, GUEST_GLOBAL, 58, bytes(full)))
        total = len(full)
        frag_id = 0x11223344
        chunk = 1440
        before = len(c.frames)
        off = 0
        while off < total:
            d = bytes(full[off:off + chunk])
            more = 1 if off + len(d) < total else 0
            fh = bytes([58, 0]) + struct.pack(">H", (off & 0xFFF8) | more) + struct.pack(">I", frag_id)
            payload = fh + d
            ip6 = (b"\x60\x00\x00\x00" + struct.pack(">H", len(payload)) + bytes([44, 64]) +
                   ROUTER_LL + GUEST_GLOBAL)
            c.wire.send(GUEST_MAC + ROUTER_MAC + b"\x86\xdd" + ip6 + payload)
            off += len(d)
            time.sleep(0.008)
        time.sleep(1.0); c.drain(0.2)
        out = c.cmd("ipv6")
        c.check("ipv6 reasm:      ok=1 fail=0 last=65512" in out,
                "64KB fragmented ICMPv6 reassembled (ok=1 last=65512)", out)
        c.check("[IPV6] reasm complete len=65512 next=58" in c.ser.text,
                "serial log 64KB reasm complete")
        replies = []
        for f in c.frames[before:]:
            p = parse_frame(f)
            if p and p["next"] == 58 and len(p["payload"]) >= 8 and p["payload"][0] == 129 and p["dst"] == ROUTER_LL:
                replies.append(p)
        c.check(len(replies) >= 1 and replies[0]["dst_mac"] == ROUTER_MAC,
                "echo reply emitted after 64KB reassembly (checksum verified)")

        # overlapping fragment rejection -> fail counter increments
        for _ in range(2):
            fh = bytes([58, 0]) + struct.pack(">H", 1) + struct.pack(">I", 0x55667788)
            data = b"\x80" + b"\0" * 15
            ip6 = (b"\x60\x00\x00\x00" + struct.pack(">H", len(fh) + len(data)) + bytes([44, 64]) +
                   ROUTER_LL + GUEST_GLOBAL)
            c.wire.send(GUEST_MAC + ROUTER_MAC + b"\x86\xdd" + ip6 + fh + data)
            time.sleep(0.05)
        time.sleep(0.3)
        out = c.cmd("ipv6")
        c.check("ipv6 reasm:      ok=1 fail=1 last=65512" in out,
                "overlapping fragments rejected (fail=1)", out)

        # lifetime update: pref=2s valid=6s, RDNSS lifetime 0 removes, router life=4s
        mark = len(c.ser.text)
        c.wire.send(ra_frame(ROUTER_LL, GUEST_LL, GUEST_MAC, router_life=4,
                             prefix=PREFIX1, valid=6, pref=2,
                             rdnss=RDNSS_ADDR, rdnss_life=0))
        time.sleep(0.4)
        out = c.cmd("ipv6")
        c.check("ipv6 dns:        (none)" in out, "RDNSS lifetime 0 removed", out)
        c.check("[IPV6] RDNSS removed " + RDNSS_TXT in c.ser.text[mark:], "serial log RDNSS removed")
        mv = re.search(r"valid=(\d+) preferred=(\d+)", out)
        c.check(bool(mv) and int(mv.group(1)) <= 6 and int(mv.group(2)) <= 2,
                "short lifetimes reflected in shell", out)
        time.sleep(3.3)
        out = c.cmd("ipv6")
        c.check(GUEST_GLOBAL_TXT + "/64 [deprecated]" in out,
                "preferred lifetime expiry -> deprecated", out)
        c.check("[IPV6] SLAAC address deprecated " + GUEST_GLOBAL_TXT in c.ser.text[mark:],
                "serial log address deprecated")
        time.sleep(4.2)
        out = c.cmd("ipv6")
        c.check("ipv6 global:     (none / waiting RA)" in out,
                "valid lifetime expiry -> address removed", out)
        c.check("ipv6 router:     (none)" in out, "router lifetime expiry -> router removed", out)
        c.check("ipv6 redirect:   (none)" in out, "router expiry clears redirect cache", out)
        c.check("[IPV6] SLAAC address expired " + GUEST_GLOBAL_TXT in c.ser.text[mark:],
                "serial log address expired")
        c.check("[IPV6] default router expired" in c.ser.text[mark:], "serial log router expired")
        open(os.path.join(workdir, "success-serial.txt"), "w").write(c.ser.text)
    finally:
        c.stop()


def run_dup_ll(img, workdir):
    print("[mode dup-ll]", flush=True)
    c = start_ctx(img, workdir, "dup-ll")
    try:
        sent = [False]
        def on_frame(f):
            if not sent[0]:
                p = parse_frame(f)
                if is_dad_ns(p, GUEST_LL):
                    c.wire.send(na_conflict_frame(GUEST_LL))
                    sent[0] = True
        ok = c.wait_prompt(40, on_frame=on_frame)
        if not sent[0]:
            c.drain(0.2)
            for f in c.frames:
                h = parse_frame(f)
                if is_dad_ns(h, GUEST_LL):
                    c.wire.send(na_conflict_frame(GUEST_LL))
                    sent[0] = True
                    break
        c.check(ok, "serial shell prompt reached", c.tail())
        c.check(sent[0], "observed LL DAD probe and injected conflict NA")
        time.sleep(2.4)
        c.drain(0.1)
        out = c.cmd("ipv6")
        c.check(GUEST_LL_TXT + "/64 [duplicate]" in out, "link-local marked duplicate", out)
        c.check("ipv6 global:     (none / waiting RA)" in out, "no global address after LL conflict", out)
        c.check("[IPV6] DAD duplicate " + GUEST_LL_TXT + " (link-local)" in c.ser.text,
                "serial log DAD duplicate link-local")
        c.check("[IPV6] DAD valid " + GUEST_LL_TXT + " (link-local)" not in c.ser.text,
                "no DAD valid after LL conflict")
        mld_seen = any(parse_mld_report(parse_frame(f)) is not None for f in c.frames)
        c.check(not mld_seen, "MLDv2 suppressed when LL address duplicate")
        open(os.path.join(workdir, "dup-ll-serial.txt"), "w").write(c.ser.text)
    finally:
        c.stop()


def run_dup_global(img, workdir):
    print("[mode dup-global]", flush=True)
    c = start_ctx(img, workdir, "dup-global")
    try:
        ok = c.wait_prompt(40)
        c.check(ok, "serial shell prompt reached", c.tail())
        # 等 LL DAD 完成
        t0 = time.time()
        while time.time() - t0 < 5:
            c.drain(0.02)
            if "[IPV6] DAD valid " + GUEST_LL_TXT + " (link-local)" in c.ser.text:
                break
            time.sleep(0.05)
        c.check("[IPV6] DAD valid " + GUEST_LL_TXT + " (link-local)" in c.ser.text,
                "LL valid before global DAD test")
        before = len(c.frames)
        c.wire.send(ra_frame(ROUTER_LL, GUEST_LL, GUEST_MAC, router_life=300,
                             prefix=PREFIX1, valid=300, pref=200))
        sent = [False]
        t0 = time.time()
        while time.time() - t0 < 0.8 and not sent[0]:
            for f in c.wire.drain(0.01):
                c.frames.append(f)
                p = parse_frame(f)
                if is_dad_ns(p, GUEST_GLOBAL):
                    c.wire.send(na_conflict_frame(GUEST_GLOBAL))
                    sent[0] = True
                    break
        c.check(sent[0], "observed global DAD probe and injected conflict NA")
        time.sleep(2.4)
        out = c.cmd("ipv6")
        c.check(GUEST_GLOBAL_TXT + "/64 [duplicate]" in out, "global marked duplicate", out)
        c.check(GUEST_LL_TXT + "/64 [valid]" in out, "link-local remains valid", out)
        c.check("[IPV6] DAD duplicate " + GUEST_GLOBAL_TXT + " (global)" in c.ser.text,
                "serial log DAD duplicate global")
        c.check("[IPV6] SLAAC address valid " + GUEST_GLOBAL_TXT not in c.ser.text,
                "no SLAAC valid after global conflict")
        out = c.cmd("ping6 2001:db8:1::1", timeout=5)
        c.check("ping6: send failed" in out, "ping6 refuses to use duplicate global", out)
        open(os.path.join(workdir, "dup-global-serial.txt"), "w").write(c.ser.text)
    finally:
        c.stop()


def main():
    if len(sys.argv) < 3:
        print("usage: ipv6_full_qemu.py <img> <workdir> [success,dup-ll,dup-global]")
        return 2
    img, workdir = sys.argv[1], sys.argv[2]
    modes = sys.argv[3].split(",") if len(sys.argv) > 3 else ["success", "dup-ll", "dup-global"]
    os.makedirs(workdir, exist_ok=True)
    try:
        for m in modes:
            if m == "success":
                run_success(img, workdir)
            elif m == "dup-ll":
                run_dup_ll(img, workdir)
            elif m == "dup-global":
                run_dup_global(img, workdir)
            else:
                print("unknown mode: " + m); return 2
        print("IPV6-FULL-GATE: PASS (%s)" % ",".join(modes), flush=True)
        open(os.path.join(workdir, "summary.txt"), "w").write("IPV6-FULL-GATE: PASS (%s)\n" % ",".join(modes))
        return 0
    except Exception as e:
        print("IPV6-FULL-GATE: FAIL: %s" % e, flush=True)
        open(os.path.join(workdir, "summary.txt"), "w").write("IPV6-FULL-GATE: FAIL: %s\n" % e)
        return 1


if __name__ == "__main__":
    sys.exit(main())
