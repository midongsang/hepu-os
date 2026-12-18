#!/usr/bin/env python3
"""P0 DNS 抗投毒门禁：QEMU e1000 二层 DHCP/ARP/DNS 模拟 + 投毒注入。

验证 HepuOS 64 位 DNS 客户端：
  - CSPRNG 事务 ID + 每次查询随机 UDP 源端口
  - 严格校验源 IP/端口/ID/QR/opcode/问题区回显（QNAME/QTYPE/QCLASS）
  - answer owner 必须属于 QNAME 或合法 CNAME 链；解压 CNAME 并拒绝环/域外 owner
  - authority/additional 不当作答案、不进入缓存；TTL=0 不缓存；清洗后的答案才缓存
  - 仅使用 DHCP 下发的 DNS 服务器（无硬编码公共后备）
  - 畸形压缩指针/截断报文/多问题区被拒绝且不崩溃；缓存命中与 dns flush 生效
"""
import os, sys, time, socket, struct, subprocess

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "regress"))
import gate64

QEMU = os.environ.get("QEMU64", "qemu-system-x86_64")
DATADIR = os.environ.get("QEMU_DATADIR", "")
MODDIR = os.environ.get("QEMU_MODULE_DIR", "")
if MODDIR:
    os.environ["QEMU_MODULE_DIR"] = MODDIR

GUEST_MAC = bytes.fromhex("525400aabb01")
DNS_MAC = bytes.fromhex("525400aabb53")
ROGUE_MAC = bytes.fromhex("525400aabb99")

GUEST_IP = socket.inet_aton("10.0.2.15")
SERVER_IP = socket.inet_aton("10.0.2.3")
GW_IP = socket.inet_aton("10.0.2.2")
MASK_IP = socket.inet_aton("255.255.255.0")
BCAST_IP = socket.inet_aton("255.255.255.255")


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


def ipv4_packet(src, dst, proto, payload, ident=1):
    hdr = bytearray(struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + len(payload), ident, 0,
                                64, proto, 0, src, dst))
    struct.pack_into(">H", hdr, 10, csum(bytes(hdr)))
    return bytes(hdr) + payload


def make_udp_frame(dst_mac, src_mac, src_ip, dst_ip, sport, dport, payload):
    udp = bytearray(struct.pack("!HHHH", sport, dport, 8 + len(payload), 0) + payload)
    c = upper_csum(src_ip, dst_ip, 17, bytes(udp))
    struct.pack_into(">H", udp, 6, c if c else 0xffff)
    ip = ipv4_packet(src_ip, dst_ip, 17, bytes(udp))
    frame = dst_mac + src_mac + b"\x08\x00" + ip
    if len(frame) < 60:
        frame += b"\0" * (60 - len(frame))
    return frame


def arp_reply(frame):
    if len(frame) < 42 or frame[12:14] != b"\x08\x06":
        return None
    arp = frame[14:]
    if struct.unpack("!H", arp[6:8])[0] != 1:   # request
        return None
    sha = arp[8:14]; spa = arp[14:18]; tpa = arp[24:28]
    if tpa not in (SERVER_IP, GW_IP):
        return None
    reply = struct.pack("!HHBBH", 1, 0x0800, 6, 4, 2)
    reply += DNS_MAC + tpa + sha + spa
    return sha + DNS_MAC + b"\x08\x06" + reply


def parse_ipv4_udp(frame):
    if len(frame) < 14 + 20 + 8 or frame[12:14] != b"\x08\x00":
        return None
    ip = frame[14:]
    ihl = (ip[0] & 0x0f) * 4
    if ihl < 20 or len(ip) < ihl + 8 or ip[9] != 17:
        return None
    total = struct.unpack("!H", ip[2:4])[0]
    if total < ihl + 8 or total > len(ip):
        return None
    src_ip, dst_ip = ip[12:16], ip[16:20]
    udp = ip[ihl:total]
    sport, dport, ulen, _ = struct.unpack("!HHHH", udp[:8])
    if ulen < 8 or ulen > len(udp):
        return None
    return {"src_mac": frame[6:12], "dst_mac": frame[0:6],
            "src_ip": src_ip, "dst_ip": dst_ip, "sport": sport,
            "dport": dport, "payload": udp[8:ulen]}


def dhcp_reply_payload(req, msg_type):
    xid = req[4:8]
    pkt = bytearray(240 + 96)
    pkt[0] = 2; pkt[1] = 1; pkt[2] = 6; pkt[3] = 0
    pkt[4:8] = xid
    pkt[16:20] = GUEST_IP
    pkt[20:24] = SERVER_IP
    pkt[28:34] = req[28:34] if len(req) >= 34 else GUEST_MAC
    pkt[236:240] = struct.pack("!I", 0x63825363)
    o = 240

    def opt(code, val):
        nonlocal o
        pkt[o] = code; pkt[o + 1] = len(val); pkt[o + 2:o + 2 + len(val)] = val
        o += 2 + len(val)
    opt(53, bytes([msg_type]))
    opt(54, SERVER_IP)
    opt(1, MASK_IP)
    opt(3, GW_IP)
    opt(6, SERVER_IP)
    opt(51, struct.pack("!I", 3600))
    opt(58, struct.pack("!I", 1800))
    opt(59, struct.pack("!I", 3150))
    pkt[o] = 255
    return bytes(pkt[:o + 1])


def dhcp_msg_type(req):
    if len(req) < 240 or req[236:240] != struct.pack("!I", 0x63825363):
        return None
    i = 240
    while i < len(req):
        c = req[i]
        if c == 255:
            break
        if c == 0:
            i += 1; continue
        if i + 2 > len(req):
            break
        l = req[i + 1]
        if i + 2 + l > len(req):
            break
        if c == 53 and l >= 1:
            return req[i + 2]
        i += 2 + l
    return None


def encode_name(name):
    out = b""
    for label in name.rstrip(".").split("."):
        b = label.encode("ascii")
        out += bytes([len(b)]) + b
    return out + b"\0"


def parse_name(buf, off):
    labels = []
    jumps = 0
    end = off
    jumped = False
    while off < len(buf):
        l = buf[off]
        if l == 0:
            off += 1
            if not jumped:
                end = off
            return ".".join(labels), end
        if (l & 0xc0) == 0xc0:
            if off + 1 >= len(buf):
                return None, None
            ptr = ((l & 0x3f) << 8) | buf[off + 1]
            if not jumped:
                end = off + 2
            jumped = True
            off = ptr
            jumps += 1
            if jumps > 32:
                return None, None
            continue
        if l & 0xc0:
            return None, None
        off += 1
        labels.append(buf[off:off + l].decode("ascii", "replace"))
        off += l
    return None, None


def parse_dns_query(payload):
    if len(payload) < 12:
        return None
    qid, flags, qd, an, ns, ar = struct.unpack("!HHHHHH", payload[:12])
    if qd != 1:
        return None
    qname, off = parse_name(payload, 12)
    if qname is None or off + 4 > len(payload):
        return None
    qtype, qclass = struct.unpack("!HH", payload[off:off + 4])
    return {"id": qid, "flags": flags, "qname": qname, "qtype": qtype,
            "qclass": qclass, "qbytes": payload[12:off + 4], "qend": off + 4,
            "raw": payload}


def rr(owner, rtype, rdata, ttl=300, rclass=1, owner_raw=None):
    ob = owner_raw if owner_raw is not None else encode_name(owner)
    return ob + struct.pack("!HHIH", rtype, rclass, ttl & 0xffffffff, len(rdata)) + rdata


def build_dns(qid, question, answers=None, additional=None, flags=0x8180,
              qdcount=1, ancount=None, arcount=None):
    answers = answers or []
    additional = additional or []
    h = struct.pack("!HHHHHH", qid, flags, qdcount,
                    len(answers) if ancount is None else ancount, 0,
                    len(additional) if arcount is None else arcount)
    return h + question + b"".join(answers) + b"".join(additional)


def a_data(ip):
    return socket.inet_aton(ip)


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

    def send(self, frame):
        self.sock.sendto(frame, ("127.0.0.1", self.lport))

    def recv(self):
        try:
            d, _ = self.sock.recvfrom(65535)
            return d
        except (BlockingIOError, socket.timeout):
            return None

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


class Ctx:
    def __init__(self, img, workdir):
        self.img = img
        self.workdir = workdir
        self.wire = Wire()
        self.proc = None
        self.ser = None
        self.serial_path = os.path.join(workdir, "serial.sock")
        self.mon_path = os.path.join(workdir, "monitor.sock")
        for p in (self.serial_path, self.mon_path):
            if os.path.exists(p):
                os.unlink(p)
        self.qlog = open(os.path.join(workdir, "qemu.log"), "wb")
        self.checks = []
        self.dns_queries = []
        self.frames = []
        self.handler = None
        self.dhcp_offers = 0
        self.dhcp_acks = 0

    def start(self):
        cmd = [QEMU, "-L", DATADIR, "-rtc", "base=localtime",
               "-drive", "format=raw,file=%s,file.locking=off,snapshot=on" % self.img,
               "-m", "1024", "-smp", "1", "-display", "none", "-vga", "std",
               "-monitor", "unix:%s,server=on,wait=off" % self.mon_path,
               "-serial", "unix:%s,server=on,wait=on" % self.serial_path,
               "-netdev", "socket,id=n1,udp=127.0.0.1:%d,localaddr=127.0.0.1:%d" %
               (self.wire.port, self.wire.lport),
               "-device", "e1000,netdev=n1,mac=52:54:00:aa:bb:01"]
        self.proc = subprocess.Popen(cmd, stdout=self.qlog, stderr=subprocess.STDOUT,
                                     env=os.environ.copy())
        self.ser = gate64.Serial(self.serial_path)

    def send_dns(self, q, payload, src_ip=SERVER_IP, src_port=53, src_mac=DNS_MAC):
        frame = make_udp_frame(GUEST_MAC, src_mac, src_ip, GUEST_IP,
                               src_port, q["sport"], payload)
        self.wire.send(frame)

    def handle_frame(self, f):
        self.frames.append(f)
        if os.environ.get("DNS_GATE_DEBUG"):
            print("  [frame] len=%d type=%s" % (len(f), f[12:14].hex() if len(f) >= 14 else "?"), flush=True)
        if len(f) >= 14 and f[12:14] == b"\x08\x06":
            r = arp_reply(f)
            if r:
                self.wire.send(r)
            return
        p = parse_ipv4_udp(f)
        if not p:
            if os.environ.get("DNS_GATE_DEBUG"):
                ip=f[14:]
                print("  [frame] not udp-ipv4 ihl=%s proto=%s tot=%s len=%d hex=%s" % ((ip[0]&0xf)*4 if len(ip)>0 else -1, ip[9] if len(ip)>9 else -1, struct.unpack("!H", ip[2:4])[0] if len(ip)>=4 else -1, len(ip), f[14:60].hex()), flush=True)
            return
        if os.environ.get("DNS_GATE_DEBUG"):
            print("  [frame] udp %s:%d -> %s:%d len=%d" % (socket.inet_ntoa(p["src_ip"]), p["sport"], socket.inet_ntoa(p["dst_ip"]), p["dport"], len(p["payload"])), flush=True)
        if p["dport"] == 67:
            mt = dhcp_msg_type(p["payload"])
            if mt in (1, 3) and (p["src_ip"] == b"\0\0\0\0" or p["dst_ip"] == BCAST_IP):
                rep = dhcp_reply_payload(p["payload"], 2 if mt == 1 else 5)
                udp = bytearray(struct.pack("!HHHH", 67, 68, 8 + len(rep), 0) + rep)
                udp[6:8] = b"\0\0"
                ip = ipv4_packet(SERVER_IP, BCAST_IP, 17, bytes(udp), ident=7)
                fr = b"\xff" * 6 + DNS_MAC + b"\x08\x00" + ip
                if len(fr) < 60:
                    fr += b"\0" * (60 - len(fr))
                self.wire.send(fr)
                if mt == 1:
                    self.dhcp_offers += 1
                else:
                    self.dhcp_acks += 1
                if os.environ.get("DNS_GATE_DEBUG"):
                    print("  [dhcp] got type=%d -> sent %d, offers=%d acks=%d" % (mt, 2 if mt == 1 else 5, self.dhcp_offers, self.dhcp_acks), flush=True)
            return
        if p["dport"] == 53 and p["src_ip"] == GUEST_IP and p["dst_ip"] == SERVER_IP:
            q = parse_dns_query(p["payload"])
            if q:
                q["src_ip"] = p["src_ip"]; q["dst_ip"] = p["dst_ip"]
                q["sport"] = p["sport"]; q["dst_mac"] = p["dst_mac"]
                q["src_mac"] = p["src_mac"]
                self.dns_queries.append(q)
                if self.handler:
                    self.handler(q)

    def pump(self, wait=0.0):
        end = time.time() + wait
        while True:
            f = self.wire.recv()
            if f is not None:
                self.handle_frame(f)
                continue
            if time.time() >= end:
                break
            time.sleep(0.004)

    def wait_prompt(self, timeout=45):
        t0 = time.time()
        last_send = 0
        while time.time() - t0 < timeout:
            if time.time() - last_send > 0.08:
                self.ser.send("\r")
                last_send = time.time()
            self.pump(0.0)
            if gate64.PROMPT in self.ser.text:
                self.pump(0.05)
                return True
            time.sleep(0.01)
        return False

    def cmd(self, c, timeout=10.0, handler=None):
        old = self.handler
        self.handler = handler
        m = self.ser.mark()
        self.ser.send(c + "\r")
        end = time.time() + timeout
        while time.time() < end:
            self.pump(0.0)
            if gate64.PROMPT in self.ser.since(m):
                break
            time.sleep(0.02)
        self.handler = old
        self.pump(0.03)
        return self.ser.since(m)

    def stats(self):
        out = self.cmd("dns stats")
        import re
        m = re.search(r"queries=(\d+) answers=(\d+) rejected=(\d+) hits=(\d+) entries=(\d+) strict=(\d+)", out)
        if not m:
            raise AssertionError("dns stats missing: " + out)
        return dict(queries=int(m.group(1)), answers=int(m.group(2)),
                    rejected=int(m.group(3)), hits=int(m.group(4)),
                    entries=int(m.group(5)), strict=int(m.group(6)))

    def check(self, cond, label, detail=""):
        self.checks.append((bool(cond), label))
        print("  " + ("PASS" if cond else "FAIL") + " " + label +
              ((" :: " + detail) if detail and not cond else ""), flush=True)
        if not cond:
            raise AssertionError(label + ((" :: " + detail) if detail else ""))

    def stop(self):
        try:
            if self.ser:
                open(os.path.join(self.workdir, "serial-fail.txt"), "w").write(self.ser.text)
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


BCAST_MAC = b"\xff" * 6


def run_gate(img, workdir):
    os.makedirs(workdir, exist_ok=True)
    c = Ctx(img, workdir)
    c.start()
    try:
        ok = c.wait_prompt(45)
        c.check(ok, "serial shell prompt reached", "\n".join(c.ser.text.splitlines()[-40:]))
        for _ in range(100):
            if c.dhcp_acks >= 1:
                break
            c.ser.send("\r")
            c.pump(0.05)
        c.ser.send("\r")
        c.pump(0.2)
        c.check(c.dhcp_acks >= 1, "QEMU guest obtained DHCP lease from test responder")
        out = c.cmd("ifconfig")
        c.check("inet 10.0.2.15" in out, "guest IPv4 lease is 10.0.2.15", out)
        st = c.stats()
        c.check(st["queries"] == 0 and st["answers"] == 0 and st["rejected"] == 0 and
                st["hits"] == 0 and st["entries"] == 0 and st["strict"] == 1,
                "initial dns stats zero and strict=1", str(st))

        # ---------- 1) 综合投毒拒绝 + 合法应答 ----------
        q0 = {}
        def h_poison(q):
            if q["qname"] != "poison.test":
                raise AssertionError("unexpected qname " + q["qname"])
            if q0:
                return
            q0.update(q)
            qb = q["qbytes"]; qid = q["id"]
            good_ans = lambda ip: [rr("poison.test", 1, a_data(ip), 300)]
            # 错误源 IP / 源端口 / 事务 ID
            c.send_dns(q, build_dns(qid, qb, good_ans("6.6.6.6")), src_ip=socket.inet_aton("10.0.2.99"))
            c.send_dns(q, build_dns(qid, qb, good_ans("6.6.6.7")), src_port=5353)
            c.send_dns(q, build_dns(qid ^ 1, qb, good_ans("6.6.6.8")))
            # 错误问题区：QNAME / QTYPE / QCLASS
            evil_q = encode_name("evil.test") + struct.pack("!HH", 1, 1)
            c.send_dns(q, build_dns(qid, evil_q, [rr("evil.test", 1, a_data("6.6.6.9"), 300)]))
            qtype_bad = qb[:-4] + struct.pack("!HH", 28, 1)
            c.send_dns(q, build_dns(qid, qtype_bad, [rr("poison.test", 1, a_data("6.6.6.10"), 300)]))
            qclass_bad = qb[:-4] + struct.pack("!HH", 1, 3)
            c.send_dns(q, build_dns(qid, qclass_bad, [rr("poison.test", 1, a_data("6.6.6.11"), 300)]))
            # QR=0 / opcode=1
            c.send_dns(q, build_dns(qid, qb, good_ans("6.6.6.12"), flags=0x0100))
            c.send_dns(q, build_dns(qid, qb, good_ans("6.6.6.13"), flags=0x8980))
            # 答案 owner 域外
            c.send_dns(q, build_dns(qid, qb, [rr("evil.test", 1, a_data("6.6.6.14"), 300)]))
            # 仅 additional 里有 A（不得当作答案）
            c.send_dns(q, build_dns(qid, qb, [], ancount=0,
                                    additional=[rr("poison.test", 1, a_data("6.6.6.15"), 300)]))
            # 畸形：头截断 / 指针指向 header / qdcount=2 / answer rdata 截断
            c.send_dns(q, struct.pack("!HHHH", qid, 0x8180, 1, 0))
            bad_ptr = struct.pack("!HHHHHH", qid, 0x8180, 1, 0, 0, 0) + b"\xc0\x00" + struct.pack("!HH", 1, 1)
            c.send_dns(q, bad_ptr)
            c.send_dns(q, build_dns(qid, qb, [rr("poison.test", 1, a_data("6.6.6.16"))], qdcount=2))
            trunc = (struct.pack("!HHHHHH", qid, 0x8180, 1, 1, 0, 0) + qb +
                     b"\xc0\x0c" + struct.pack("!HHIH", 1, 1, 300, 100) + b"\x01\x02")
            c.send_dns(q, trunc)
            # 合法应答 + additional 里夹带 victim.test 投毒（应被丢弃且不缓存）
            good = build_dns(qid, qb, good_ans("10.9.9.9"),
                             additional=[rr("victim.test", 1, a_data("6.6.6.6"), 300)])
            c.send_dns(q, good)

        out = c.cmd("dns poison.test", timeout=12, handler=h_poison)
        c.check("dns: A poison.test -> 10.9.9.9" in out, "valid answer accepted after poison burst", out)
        c.check(bool(q0), "captured upstream DNS query for poison.test")
        if q0:
            c.check(q0["id"] != 0, "query transaction ID non-zero")
            c.check(49152 <= q0["sport"] <= 65535, "query source port in ephemeral range", str(q0["sport"]))
            c.check(q0["dst_ip"] == SERVER_IP, "query sent to DHCP-provided DNS server")
            c.check(q0["dst_mac"] == DNS_MAC, "DNS query resolved server MAC via ARP")
        st = c.stats()
        c.check(st["queries"] == 1 and st["answers"] == 1 and st["entries"] == 1,
                "stats after poison test: 1 query / 1 valid answer / 1 cache entry", str(st))
        c.check(st["rejected"] >= 14, "all poison/malformed responses counted as rejected", str(st))

        # ---------- 2) 缓存命中不重新发包 ----------
        before_q = len(c.dns_queries)
        def h_nocache(q):
            raise AssertionError("cache hit expected, got query " + q["qname"])
        out = c.cmd("dns poison.test", handler=h_nocache)
        c.check("dns: A poison.test -> 10.9.9.9" in out, "cached answer reused", out)
        c.check(len(c.dns_queries) == before_q, "cache hit did not emit DNS query")
        st2 = c.stats()
        c.check(st2["hits"] >= 1 and st2["queries"] == st["queries"], "cache hit stat incremented", str(st2))

        # ---------- 3) dns flush 后重新查询，验证 ID/源端口随机化 ----------
        out = c.cmd("dns flush")
        c.check("dns: cache flushed" in out, "dns flush command works", out)
        stf = c.stats()
        c.check(stf["entries"] == 0, "cache empty after flush", str(stf))
        q1 = {}
        def h_second(q):
            if not q1:
                q1.update(q)
                c.send_dns(q, build_dns(q["id"], q["qbytes"],
                                        [rr("poison.test", 1, a_data("10.9.9.10"), 300)]))
        out = c.cmd("dns poison.test", handler=h_second)
        c.check("dns: A poison.test -> 10.9.9.10" in out, "fresh query after flush returns new answer", out)
        c.check(bool(q1) and q1["id"] != q0.get("id") and q1["sport"] != q0.get("sport"),
                "post-flush query has fresh random ID and source port",
                "old id=%s port=%s new id=%s port=%s" % (q0.get("id"), q0.get("sport"),
                                                         q1.get("id"), q1.get("sport")))

        # ---------- 4) CNAME 链（压缩指针解压）+ 域外 owner 拒绝 + CNAME 环拒绝 ----------
        qcdn = {}
        def h_cname(q):
            if qcdn:
                return
            qcdn.update(q)
            qb = q["qbytes"]
            # www.cdn.test: 偏移 12 是 \x03www，偏移 16 是 \x03cdn\x04test
            cname_rdata = b"\x04edge\xc0\x10"
            ans = [
                rr("", 5, cname_rdata, 300, owner_raw=b"\xc0\x0c"),
                rr("edge.cdn.test", 1, a_data("10.9.9.11"), 300),
            ]
            c.send_dns(q, build_dns(q["id"], qb, ans))

        out = c.cmd("dns www.cdn.test", handler=h_cname)
        c.check("dns: A www.cdn.test -> 10.9.9.11" in out, "compressed CNAME chain resolved", out)

        qcp = {}
        def h_cname_poison(q):
            if qcp:
                return
            qcp.update(q)
            qb = q["qbytes"]
            # 合法 CNAME 后夹带域外 owner 的 A：整包拒绝
            bad = [rr("cname.poison.test", 5, encode_name("edge.cdn.test"), 300),
                   rr("other.evil.test", 1, a_data("6.6.6.20"), 300)]
            c.send_dns(q, build_dns(q["id"], qb, bad))
            c.send_dns(q, build_dns(q["id"], qb,
                                    [rr("cname.poison.test", 1, a_data("10.9.9.12"), 300)]))
        out = c.cmd("dns cname.poison.test", handler=h_cname_poison)
        c.check("dns: A cname.poison.test -> 10.9.9.12" in out,
                "out-of-chain answer record rejected, valid answer accepted", out)

        qlp = {}
        def h_loop(q):
            if qlp:
                return
            qlp.update(q)
            qb = q["qbytes"]
            bad = [rr("loop.test", 5, encode_name("a.loop.test"), 300),
                   rr("a.loop.test", 5, encode_name("loop.test"), 300)]
            c.send_dns(q, build_dns(q["id"], qb, bad))
            c.send_dns(q, build_dns(q["id"], qb,
                                    [rr("loop.test", 1, a_data("10.9.9.13"), 300)]))
        out = c.cmd("dns loop.test", handler=h_loop)
        c.check("dns: A loop.test -> 10.9.9.13" in out, "CNAME loop rejected, valid answer accepted", out)

        # ---------- 5) TTL=0 不缓存；additional 投毒不污染 victim ----------
        ttl0_q = []
        def h_ttl0(q):
            ttl0_q.append(q)
            ip = "10.9.9.20" if len(ttl0_q) == 1 else "10.9.9.21"
            c.send_dns(q, build_dns(q["id"], q["qbytes"],
                                    [rr("ttl0.test", 1, a_data(ip), 0)]))
        out = c.cmd("dns ttl0.test", handler=h_ttl0)
        c.check("dns: A ttl0.test -> 10.9.9.20" in out, "TTL=0 answer returned", out)
        out = c.cmd("dns ttl0.test", handler=h_ttl0)
        c.check("dns: A ttl0.test -> 10.9.9.21" in out and len(ttl0_q) == 2,
                "TTL=0 answer was not cached", out)

        before_q = len(c.dns_queries)
        qv = {}
        def h_victim(q):
            if qv:
                return
            qv.update(q)
            c.send_dns(q, build_dns(q["id"], q["qbytes"],
                                    [rr("victim.test", 1, a_data("10.9.9.30"), 300)]))
        out = c.cmd("dns victim.test", handler=h_victim)
        c.check("dns: A victim.test -> 10.9.9.30" in out, "additional poison did not affect victim.test", out)
        c.check(len(c.dns_queries) == before_q + 1, "victim.test queried upstream (not poisoned cache)")

        # ---------- 6) 随机化样本：连续 6 个新域名 ----------
        N = 6
        base = len(c.dns_queries)
        def h_rand(q):
            last = q["qname"].split(".")[0]
            idx = int(last.replace("rand", ""))
            c.send_dns(q, build_dns(q["id"], q["qbytes"],
                                    [rr(q["qname"], 1, a_data("10.9.10.%d" % (idx + 1)), 60)]))
        for i in range(N):
            out = c.cmd("dns rand%d.test" % i, handler=h_rand)
            c.check("dns: A rand%d.test -> 10.9.10.%d" % (i, i + 1) in out,
                    "randomization query rand%d.test resolved" % i, out)
        newq = c.dns_queries[base:]
        c.check(len(newq) == N, "one upstream query per uncached name", str(len(newq)))
        ids = [q["id"] for q in newq]
        ports = [q["sport"] for q in newq]
        c.check(len(set(ids)) >= N - 1 and 0 not in ids,
                "transaction IDs randomized (distinct, non-zero)", str(ids))
        c.check(all(49152 <= p <= 65535 for p in ports) and len(set(ports)) >= N - 1,
                "UDP source ports randomized in ephemeral range", str(ports))
        c.check(not all(ids[i + 1] == ids[i] + 1 for i in range(N - 1)),
                "transaction IDs are not a predictable +1 sequence", str(ids))
        c.check(all(q["dst_ip"] == SERVER_IP and q["dst_mac"] == DNS_MAC for q in newq),
                "all queries go only to DHCP DNS server / server MAC")

        st = c.stats()
        c.check(st["entries"] >= 1 and st["rejected"] >= 16, "final stats show cache entries and rejects", str(st))

        open(os.path.join(workdir, "serial.txt"), "w").write(c.ser.text)
        open(os.path.join(workdir, "summary.txt"), "w").write("DNS-POISON-GATE: PASS\n")
        print("DNS-POISON-GATE: PASS", flush=True)
    except Exception as e:
        open(os.path.join(workdir, "serial.txt"), "w").write(c.ser.text if c.ser else "")
        print("DNS-POISON-GATE: FAIL: %s" % e, flush=True)
        raise
    finally:
        c.stop()


def main():
    if len(sys.argv) < 3:
        print("usage: dns_poison_qemu.py <img> <workdir>", file=sys.stderr)
        return 2
    run_gate(sys.argv[1], sys.argv[2])
    return 0


if __name__ == "__main__":
    sys.exit(main())