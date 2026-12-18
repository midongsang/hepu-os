#!/usr/bin/env python3
"""P0-3 可注入以太网对端模拟器（QEMU -netdev socket）。

在宿主机 TCP 端口上模拟 QEMU socket 网络后端（4 字节大端长度前缀 + 原始
以太网帧），扮演 DHCP 服务器 / ARP 网关 / 10.0.2.3 上的多端口 TCP 服务端，
用于对 HepuOS 的网卡收包路径做真实丢包、乱序、坏校验和、错序/正确 RST、
ICMP unreachable、半关闭、Nagle 与延迟 ACK 注入测试。

用法: python3 tcp_robust_sim.py <listen_port> <timeout_sec>
输出: 全部日志写 stdout（driver 重定向到 sim.log）。
"""
import select
import socket
import struct
import sys
import time

CLIENT_IP = 0x0A00020F      # DHCP 分配的 10.0.2.15
SIM_IP = 0x0A000203         # 10.0.2.3
GW_IP = 0x0A000202          # 10.0.2.2
NETMASK = 0xFFFFFF00
SIM_MAC = b'\x02\x00\x00\x00\x00\x03'
CLIENT_MAC = b'\x52\x54\x00\x12\x34\x56'

FLAGS_FIN = 0x01
FLAGS_SYN = 0x02
FLAGS_RST = 0x04
FLAGS_PSH = 0x08
FLAGS_ACK = 0x10

_ipid = 0x4100
_T0 = time.time()


def log(msg):
    print("[SIM +%7.1fms] %s" % ((time.time() - _T0) * 1000.0, msg), flush=True)


def csum(data):
    if len(data) & 1:
        data += b'\x00'
    s = 0
    for i in range(0, len(data), 2):
        s += (data[i] << 8) | data[i + 1]
    while s >> 16:
        s = (s & 0xFFFF) + (s >> 16)
    return (~s) & 0xFFFF


def ip_ntoa(ip):
    return "%d.%d.%d.%d" % ((ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF)


def make_ip(src_ip, dst_ip, proto, payload):
    global _ipid
    _ipid = (_ipid + 1) & 0xFFFF
    total = 20 + len(payload)
    ip = struct.pack('!BBHHHBBH', 0x45, 0, total, _ipid, 0, 64, proto, 0)
    ip += struct.pack('!II', src_ip, dst_ip)
    c = csum(ip)
    ip = ip[:10] + struct.pack('!H', c) + ip[12:]
    return ip + payload


def make_eth(dst_mac, eth_type, payload):
    return dst_mac + SIM_MAC + struct.pack('!H', eth_type) + payload


def make_tcp(src_ip, dst_ip, sport, dport, seq, ack, flags, payload=b'',
             opts=b'', win=65535, corrupt=False):
    off = (20 + len(opts)) // 4
    hdr = struct.pack('!HHIIBBHHH', sport, dport, seq & 0xFFFFFFFF,
                      ack & 0xFFFFFFFF, off << 4, flags, win, 0, 0) + opts
    pseudo = struct.pack('!IIBBH', src_ip, dst_ip, 0, 6, len(hdr) + len(payload))
    c = csum(pseudo + hdr + payload)
    hdr = hdr[:16] + struct.pack('!H', c) + hdr[18:]
    if corrupt:
        if payload:
            payload = payload[:-1] + bytes([payload[-1] ^ 0x5A])
        else:
            hdr = hdr[:16] + bytes([hdr[16] ^ 0x5A]) + hdr[17:]
    return make_eth(CLIENT_MAC, 0x0800, make_ip(src_ip, dst_ip, 6, hdr + payload))


def make_icmp_unreach(orig_ip_pkt):
    ihl = (orig_ip_pkt[0] & 0x0F) * 4
    inner = orig_ip_pkt[:ihl + 8]
    body = struct.pack('!BBHI', 3, 3, 0, 0) + inner
    c = csum(body)
    body = body[:2] + struct.pack('!H', c) + body[4:]
    return make_eth(CLIENT_MAC, 0x0800, make_ip(SIM_IP, CLIENT_IP, 1, body))


def make_arp_reply(req_frame, target_ip):
    sha = req_frame[6:12]
    spa = struct.unpack('!I', req_frame[14 + 14:14 + 18])[0] if len(req_frame) >= 42 else CLIENT_IP
    arp = struct.pack('!HHBBH', 1, 0x0800, 6, 4, 2)
    arp += SIM_MAC + struct.pack('!I', target_ip)
    arp += sha + struct.pack('!I', spa)
    return sha + SIM_MAC + struct.pack('!H', 0x0806) + arp


def make_dhcp_reply(req_pkt, msg_type, yiaddr, xid, client_mac):
    pkt = bytearray(240 + 64)
    pkt[0] = 2
    pkt[1] = 1
    pkt[2] = 6
    pkt[3] = 0
    pkt[4:8] = xid
    pkt[12:16] = struct.pack('!I', yiaddr)
    pkt[16:20] = struct.pack('!I', SIM_IP)
    pkt[20:24] = struct.pack('!I', SIM_IP)
    pkt[24:28] = struct.pack('!I', 0)
    pkt[28:34] = client_mac
    pkt[236:240] = struct.pack('!I', 0x63825363)
    o = 240

    def opt(code, val):
        nonlocal o
        pkt[o] = code
        pkt[o + 1] = len(val)
        pkt[o + 2:o + 2 + len(val)] = val
        o += 2 + len(val)

    opt(53, bytes([msg_type]))
    opt(54, struct.pack('!I', SIM_IP))
    opt(1, struct.pack('!I', NETMASK))
    opt(3, struct.pack('!I', GW_IP))
    opt(6, struct.pack('!I', SIM_IP))
    opt(51, struct.pack('!I', 86400))
    pkt[o] = 255
    return bytes(pkt[:o + 1])


def make_udp(src_port, dst_port, src_ip, dst_ip, payload):
    udp_len = 8 + len(payload)
    udp = struct.pack('!HHHH', src_port, dst_port, udp_len, 0)
    return make_ip(src_ip, dst_ip, 17, udp + payload)


class Sim:
    def __init__(self, sock):
        self.sock = sock
        self.conns = {}
        self.pending = []
        self.client_mac = CLIENT_MAC
        self.iss_counter = 1000
        self.dhcp_seen = 0
        self.t_end = time.time() + 120

    def send(self, frame):
        if frame:
            try:
                self.sock.sendall(struct.pack('!I', len(frame)) + frame)
            except OSError as e:
                log("send error: %s" % e)

    def later(self, delay, fn):
        self.pending.append((time.time() + delay, fn))

    def send_tcp(self, st, flags, seq=None, ack=None, payload=b'', opts=b'', corrupt=False, win=65535):
        if seq is None:
            seq = st['sseq']
        if ack is None:
            ack = st['rcv']
        frame = make_tcp(SIM_IP, CLIENT_IP, st['port'], st['sport'], seq, ack,
                         flags, payload, opts, win, corrupt)
        self.send(frame)

    # ---------------- DHCP / ARP ----------------
    def handle_arp(self, frame):
        if len(frame) < 14 + 28:
            return
        arp = frame[14:14 + 28]
        op = struct.unpack('!H', arp[6:8])[0]
        if op != 1:
            return
        tpa = struct.unpack('!I', arp[24:28])[0]
        if tpa in (SIM_IP, GW_IP):
            log("ARP reply who-has %s" % ip_ntoa(tpa))
            self.send(make_arp_reply(frame, tpa))

    def handle_dhcp(self, payload, src_mac, now):
        if len(payload) < 240:
            return
        xid = payload[4:8]
        msg_type = None
        opts = payload[240:]
        i = 0
        while i < len(opts) - 2:
            if opts[i] == 255:
                break
            if opts[i] == 0:
                i += 1
                continue
            if opts[i] == 53 and opts[i + 1] == 1:
                msg_type = opts[i + 2]
                break
            i += 2 + opts[i + 1]
        if msg_type == 1:
            rep = make_dhcp_reply(payload, 2, CLIENT_IP, xid, src_mac)
        elif msg_type == 3:
            rep = make_dhcp_reply(payload, 5, CLIENT_IP, xid, src_mac)
        else:
            return
        udp = make_udp(67, 68, SIM_IP, 0xFFFFFFFF, rep)
        self.send(b'\xff' * 6 + SIM_MAC + struct.pack('!H', 0x0800) + udp)
        if msg_type == 3:
            log("DHCP_BOUND ip=%s" % ip_ntoa(CLIENT_IP))

    # ---------------- TCP ----------------
    def handle_tcp(self, frame, ip_pkt, now):
        ihl = (ip_pkt[0] & 0x0F) * 4
        tcp = ip_pkt[ihl:]
        if len(tcp) < 20:
            return
        sport, dport, seq, ack = struct.unpack('!HHII', tcp[:12])
        doff = ((tcp[12] >> 4) & 0xF) * 4
        if doff < 20 or doff > len(tcp):
            return
        flags = tcp[13]
        payload = tcp[doff:]
        src_ip = struct.unpack('!I', ip_pkt[12:16])[0]
        dst_ip = struct.unpack('!I', ip_pkt[16:20])[0]
        if dst_ip != SIM_IP:
            return
        key = (sport, dport)

        if (flags & FLAGS_SYN) and not (flags & FLAGS_ACK):
            if dport == 7007:
                log("7007 GOT_SYN -> send ICMP type3 code3 port unreachable")
                self.send(make_icmp_unreach(ip_pkt))
                log("ICMP_SENT")
                return
            self.iss_counter = (self.iss_counter + 7919) & 0x3FFFFFFF
            iss = self.iss_counter
            st = {
                'port': dport, 'sport': sport, 'iss': iss, 'sseq': (iss + 1) & 0xFFFFFFFF,
                'rcv': (seq + 1) & 0xFFFFFFFF, 'state': 'SYN_RCVD', 't0': now,
            }
            self.conns[key] = st
            log("%d SYN sport=%d iss=%d -> SYN-ACK" % (dport, sport, iss))
            self.send_tcp(st, FLAGS_SYN | FLAGS_ACK, seq=iss, ack=st['rcv'], opts=b'\x02\x04\x05\xb4')
            return

        st = self.conns.get(key)
        if not st:
            if not (flags & FLAGS_RST):
                log("%d stray flags=0x%02x -> RST" % (dport, flags))
                f = make_tcp(SIM_IP, CLIENT_IP, dport, sport, 0, seq + len(payload), FLAGS_RST | FLAGS_ACK)
                self.send(f)
            return

        if st['state'] == 'SYN_RCVD' and (flags & FLAGS_ACK) and not (flags & FLAGS_SYN):
            st['state'] = 'ESTAB'
            st['estab_t'] = now
            log("%d ESTAB sport=%d" % (dport, sport))
            self.on_estab(st, now)
            if not payload and not (flags & FLAGS_FIN):
                return

        if flags & FLAGS_RST:
            st['state'] = 'RST'
            log("%d got RST from client" % dport)
            return

        if payload:
            self.on_data(st, seq, payload, now)

        if flags & FLAGS_FIN:
            log("%d got client FIN seq=%d" % (dport, seq))
            if dport == 7006:
                log("HALF_CLOSE_FIN=1")
                ackv = (seq + len(payload) + 1) & 0xFFFFFFFF
                st['rcv'] = ackv
                self.send_tcp(st, FLAGS_FIN | FLAGS_ACK, seq=st['sseq'], ack=ackv)
                st['sseq'] = (st['sseq'] + 1) & 0xFFFFFFFF
                st['state'] = 'CLOSED'
            else:
                ackv = (seq + len(payload) + 1) & 0xFFFFFFFF
                st['rcv'] = ackv
                self.send_tcp(st, FLAGS_ACK, ack=ackv)
                st['state'] = 'CLOSED'

        # ACK-only handling for delayed ACK scenario
        if dport == 7010 and (flags & FLAGS_ACK) and not payload:
            self.on_ack_7010(st, ack, now)

    def on_estab(self, st, now):
        p = st['port']
        if p == 7003:
            def send_ooo():
                base = st['sseq']
                st['sseq'] = (base + 1600) & 0xFFFFFFFF
                # #1 in order
                self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=base, payload=b'A' * 400)
                # #3, #4 out of order
                self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=(base + 800) & 0xFFFFFFFF, payload=b'C' * 400)
                self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=(base + 1200) & 0xFFFFFFFF, payload=b'D' * 400)
                # corrupt checksum #2 (payload is 'X' — must be dropped)
                self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=(base + 400) & 0xFFFFFFFF,
                              payload=b'X' * 400, corrupt=True)
                log("7003 SENT_OOO_AND_BAD_CSUM base=%d" % base)

                def send_second():
                    self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=(base + 400) & 0xFFFFFFFF,
                                  payload=b'B' * 400)
                    log("7003 SENT_REAL_SEG2")
                self.later(0.08, send_second)
            self.later(0.05, send_ooo)
        elif p == 7006:
            def send_bye():
                base = st['sseq']
                st['sseq'] = (base + 3) & 0xFFFFFFFF
                self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=base, payload=b'BYE')
                log("7006 SENT_BYE")
                def send_fin():
                    self.send_tcp(st, FLAGS_FIN | FLAGS_ACK, seq=st['sseq'])
                    st['sseq'] = (st['sseq'] + 1) & 0xFFFFFFFF
                    log("7006 SENT_FIN")
                self.later(0.03, send_fin)
            self.later(0.03, send_bye)
        elif p == 7010:
            def send_data():
                base = st['sseq']
                st['sseq'] = (base + 16) & 0xFFFFFFFF
                st['dack_sent_t'] = time.time()
                st['dack_sseq_after'] = st['sseq']
                self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=base, payload=b'DELAYED_ACK_DATA')
                log("7010 SENT_DELAYED_DATA")
            self.later(0.15, send_data)

    def on_ack_7010(self, st, ack, now):
        if 'dack_sent_t' in st and 'dack_sseq_after' in st and not st.get('dack_ack_logged'):
            if ack == st['dack_sseq_after']:
                dt = (now - st['dack_sent_t']) * 1000.0
                st['dack_ack_logged'] = True
                verdict = "DACK_DELAYED_OK" if dt >= 25.0 else "DACK_TOO_FAST"
                log("7010 ACK_DELAY_MS=%.1f %s" % (dt, verdict))

    def on_data(self, st, seq, payload, now):
        p = st['port']
        if p == 7001:
            if 'got_first' not in st:
                st['got_first'] = True
                st['base'] = seq
                st['plen'] = len(payload)
                st['t_drop1'] = now
                log("7001 DROP1 seq=%d len=%d" % (seq, len(payload)))
            elif not st.get('got_retx1') and seq == st['base']:
                st['got_retx1'] = True
                st['t_retx1'] = now
                dt = (now - st['t_drop1']) * 1000.0
                st['dt1'] = dt
                log("7001 RETX1 dt_ms=%.1f (dropped again)" % dt)
            elif not st.get('got_retx2') and seq == st['base']:
                st['got_retx2'] = True
                dt2 = (now - st['t_retx1']) * 1000.0
                dt1 = st.get('dt1', 0.0)
                verdict = "RTO_BACKOFF_OK" if (dt1 >= 50.0 and dt2 > dt1 * 1.25) else "RTO_BACKOFF_FAIL"
                log("7001 RETX2 dt_ms=%.1f first_dt_ms=%.1f %s" % (dt2, dt1, verdict))
                st['rcv'] = (seq + len(payload)) & 0xFFFFFFFF
                self.send_tcp(st, FLAGS_ACK)
                self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=st['sseq'], payload=b'OK1!')
                st['sseq'] = (st['sseq'] + 4) & 0xFFFFFFFF
                log("7001 SENT_OK1")
        elif p == 7002:
            if 'base' not in st:
                st['base'] = seq
                st['drop_seq'] = (seq + 1200) & 0xFFFFFFFF
                st['buf'] = bytearray(8760)
                st['have'] = bytearray(8760)
                st['contig'] = 0
                st['dup_sent'] = 0
                self.fill_7002(st, seq, payload)
                self.send_tcp(st, FLAGS_ACK, ack=(st['base'] + st['contig']) & 0xFFFFFFFF)
                log("7002 SEG1_ACKED seq=%d len=%d rcv=%d" % (seq, len(payload), (st['base'] + st['contig']) & 0xFFFFFFFF))
                self.check_7002(st)
                return
            base = st['base']
            if seq == st['drop_seq']:
                if not st.get('dropped'):
                    st['dropped'] = True
                    st['t_drop'] = now
                    log("7002 DROP_SEG2 seq=%d len=%d" % (seq, len(payload)))
                elif not st.get('retransmitted'):
                    st['retransmitted'] = True
                    self.fill_7002(st, seq, payload)
                    if 't_dup3' in st:
                        dt = (now - st['t_dup3']) * 1000.0
                        verdict = "FAST_RETX_OK" if dt < 150.0 else "FAST_RETX_SLOW"
                        log("7002 FAST_RETX_DT_MS=%.1f %s" % (dt, verdict))
                    else:
                        log("7002 FAST_RETX_NO_DUP3")
                    self.send_tcp(st, FLAGS_ACK, ack=(base + st['contig']) & 0xFFFFFFFF)
                    log("7002 AFTER_RETX_ACK ack=%d contig=%d" % ((base + st['contig']) & 0xFFFFFFFF, st['contig']))
                    self.check_7002(st)
                else:
                    self.fill_7002(st, seq, payload)
                    self.send_tcp(st, FLAGS_ACK, ack=(base + st['contig']) & 0xFFFFFFFF)
                return
            before = st['contig']
            self.fill_7002(st, seq, payload)
            if st['contig'] > before:
                self.send_tcp(st, FLAGS_ACK, ack=(base + st['contig']) & 0xFFFFFFFF)
                log("7002 IN_ORDER_ACK ack=%d contig=%d" % ((base + st['contig']) & 0xFFFFFFFF, st['contig']))
                self.check_7002(st)
            else:
                if st.get('retransmitted'):
                    self.send_tcp(st, FLAGS_ACK, ack=(base + st['contig']) & 0xFFFFFFFF)
                else:
                    st['dup_sent'] += 1
                    self.send_tcp(st, FLAGS_ACK, ack=(base + st['contig']) & 0xFFFFFFFF)
                    log("7002 DUPACK #%d ack=%d (ooo seq=%d len=%d)" % (
                        st['dup_sent'], (base + st['contig']) & 0xFFFFFFFF, seq, len(payload)))
                    if st['dup_sent'] == 3:
                        st['t_dup3'] = now
                        log("7002 DUPACK3_SENT")
        elif p == 7004:
            if payload == b'ping' and not st.get('ping1'):
                st['ping1'] = True
                st['rcv'] = (seq + 4) & 0xFFFFFFFF
                self.send_tcp(st, FLAGS_ACK)
                bad_seq = (st['sseq'] + 5000) & 0xFFFFFFFF
                self.send(make_tcp(SIM_IP, CLIENT_IP, 7004, st['sport'], bad_seq, 0, FLAGS_RST))
                log("7004 WRONG_RST_SENT seq=%d (expected peer rcv_nxt=%d)" % (bad_seq, st['sseq']))
                def send_pong():
                    self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=st['sseq'], payload=b'PONG')
                    st['sseq'] = (st['sseq'] + 4) & 0xFFFFFFFF
                    log("7004 SENT_PONG_AFTER_WRONG_RST")
                self.later(0.02, send_pong)
            elif payload == b'ping2' and st.get('ping1'):
                st['rcv'] = (seq + 5) & 0xFFFFFFFF
                self.send_tcp(st, FLAGS_ACK)
                self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=st['sseq'], payload=b'PONG2')
                st['sseq'] = (st['sseq'] + 5) & 0xFFFFFFFF
                log("7004 ALIVE_AFTER_WRONG_RST")
        elif p == 7005:
            if payload == b'boom' and not st.get('boom'):
                st['boom'] = True
                st['rcv'] = (seq + 4) & 0xFFFFFFFF
                self.send_tcp(st, FLAGS_ACK)
                self.send(make_tcp(SIM_IP, CLIENT_IP, 7005, st['sport'], st['sseq'], st['rcv'],
                                   FLAGS_RST | FLAGS_ACK))
                log("7005 VALID_RST_SENT seq=%d ack=%d" % (st['sseq'], st['rcv']))
        elif p == 7008:
            if payload == b'AAAA' and not st.get('got_a'):
                st['got_a'] = True
                st['t_a'] = now
                st['base'] = seq
                log("7008 AAAA received seq=%d" % seq)
                def send_ack():
                    st['rcv'] = (st['base'] + 4) & 0xFFFFFFFF
                    self.send_tcp(st, FLAGS_ACK)
                    log("7008 ACK_FOR_AAAA_SENT")
                self.later(0.12, send_ack)
            elif payload == b'BBBB' and st.get('got_a') and not st.get('got_b'):
                st['got_b'] = True
                gap = (now - st['t_a']) * 1000.0
                verdict = "NAGLE_OK" if gap >= 60.0 else "NAGLE_FAIL"
                log("7008 BBBB received; NAGLE_HELD_MS=%.1f %s" % (gap, verdict))
                st['rcv'] = (seq + 4) & 0xFFFFFFFF
                self.send_tcp(st, FLAGS_ACK)
                self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=st['sseq'], payload=b'NAG1')
                st['sseq'] = (st['sseq'] + 4) & 0xFFFFFFFF
        elif p == 7009:
            if payload == b'CCCC' and not st.get('got_c'):
                st['got_c'] = True
                st['t_c'] = now
                log("7009 CCCC received seq=%d" % seq)
            elif payload == b'DDDD' and st.get('got_c') and not st.get('got_d'):
                st['got_d'] = True
                gap = (now - st['t_c']) * 1000.0
                verdict = "NODELAY_OK" if gap < 50.0 else "NODELAY_FAIL"
                log("7009 DDDD received; NODELAY_GAP_MS=%.1f %s" % (gap, verdict))
                st['rcv'] = (seq + 4) & 0xFFFFFFFF
                self.send_tcp(st, FLAGS_ACK)
                self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=st['sseq'], payload=b'NAG2')
                st['sseq'] = (st['sseq'] + 5) & 0xFFFFFFFF
            elif payload == b'CCCCDDDD' and not st.get('got_d'):
                st['got_c'] = st['got_d'] = True
                log("7009 CCCC+DDDD coalesced; NODELAY_GAP_MS=0.0 NODELAY_OK")
                st['rcv'] = (seq + 8) & 0xFFFFFFFF
                self.send_tcp(st, FLAGS_ACK)
                self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=st['sseq'], payload=b'NAG2')
                st['sseq'] = (st['sseq'] + 4) & 0xFFFFFFFF
            else:
                log("7009 unexpected payload len=%d %r" % (len(payload), payload[:12]))

    def fill_7002(self, st, seq, payload):
        base = st['base']
        off = (seq - base) & 0xFFFFFFFF
        if off > 0x7FFFFFFF:
            return
        for i, b in enumerate(payload):
            pos = off + i
            if pos < 8760:
                st['buf'][pos] = b
                st['have'][pos] = 1
        while st['contig'] < 8760 and st['have'][st['contig']]:
            st['contig'] += 1

    def check_7002(self, st):
        if st.get('done') or st['contig'] < 8760:
            return
        st['done'] = True
        data = bytes(st['buf'])
        ok = len(data) == 8760
        if ok:
            for i, b in enumerate(data):
                if b != ((i * 131 + 7) & 0xFF):
                    ok = False
                    break
        log("7002 PAYLOAD_%s total=%d contig=%d" % ("OK" if ok else "FAIL", len(data), st['contig']))
        if ok:
            self.send_tcp(st, FLAGS_PSH | FLAGS_ACK, seq=st['sseq'], payload=b'OK2!')
            st['sseq'] = (st['sseq'] + 4) & 0xFFFFFFFF
            log("7002 SENT_OK2")

    def handle_frame(self, frame, now):
        if len(frame) < 14:
            return
        self.client_mac = frame[6:12]
        etype = struct.unpack('!H', frame[12:14])[0]
        if etype == 0x0806:
            self.handle_arp(frame)
            return
        if etype != 0x0800:
            return
        ip = frame[14:]
        if len(ip) < 20 or (ip[0] >> 4) != 4:
            return
        ihl = (ip[0] & 0xF) * 4
        proto = ip[9]
        if proto == 17 and len(ip) >= ihl + 8:
            udp = ip[ihl:]
            sport, dport = struct.unpack('!HH', udp[:4])
            if dport == 67:
                self.handle_dhcp(udp[8:], self.client_mac, now)
            elif dport == 7011:
                log("7011 UDP received sport=%d -> ICMP port unreachable" % sport)
                self.send(make_icmp_unreach(ip))
                log("UDP_ICMP_SENT")
        elif proto == 6:
            self.handle_tcp(frame, ip, now)


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 18123
    dur = float(sys.argv[2]) if len(sys.argv) > 2 else 90.0
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(('127.0.0.1', port))
    srv.listen(1)
    srv.settimeout(30.0)
    log("LISTENING port=%d" % port)
    try:
        conn, addr = srv.accept()
    except socket.timeout:
        log("ACCEPT_TIMEOUT")
        return 2
    log("QEMU_CONNECTED from %s" % (addr,))
    conn.setblocking(False)
    sim = Sim(conn)
    buf = b''
    t_end = time.time() + dur
    try:
        while time.time() < t_end:
            now = time.time()
            due = [x for x in sim.pending if x[0] <= now]
            if due:
                sim.pending = [x for x in sim.pending if x[0] > now]
                for _, fn in due:
                    try:
                        fn()
                    except Exception as e:
                        log("pending error: %s" % e)
            r, _, _ = select.select([conn], [], [], 0.005)
            if r:
                try:
                    data = conn.recv(65536)
                except BlockingIOError:
                    continue
                if not data:
                    log("QEMU_CLOSED")
                    break
                buf += data
                while len(buf) >= 4:
                    ln = struct.unpack('!I', buf[:4])[0]
                    if ln > 65536:
                        log("bad frame length %d" % ln)
                        buf = b''
                        break
                    if len(buf) < 4 + ln:
                        break
                    frame = buf[4:4 + ln]
                    buf = buf[4 + ln:]
                    try:
                        sim.handle_frame(frame, time.time())
                    except Exception as e:
                        log("frame error: %s" % e)
    finally:
        try:
            conn.close()
        except OSError:
            pass
        srv.close()
    log("SIM_EXIT duration_elapsed=%.1f" % (dur - max(0.0, t_end - time.time())))
    return 0


if __name__ == '__main__':
    sys.exit(main())
