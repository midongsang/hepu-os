#!/usr/bin/env python3
"""Minimal addr2line for HepuOS TCC ELF64 binaries using .stab/.stabstr.

TinyCC x86_64 emits classic 12-byte STABS records even in ELF64.  This tool
reads only the standard ELF section table and the STABS payload, so it works
without binutils or pyelftools.  It is intended for mapping a serial RIP from
an in-OS crash to source file and line.

Usage:
    hepu-addr2line.py [-f] <elf> <address> [<address> ...]
"""
import struct
import sys


def read_sections(data):
    if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        raise SystemExit("not a little-endian ELF64 file")
    shoff = struct.unpack_from("<Q", data, 0x28)[0]
    shentsize = struct.unpack_from("<H", data, 0x3A)[0]
    shnum = struct.unpack_from("<H", data, 0x3C)[0]
    shstrndx = struct.unpack_from("<H", data, 0x3E)[0]
    if not shoff or shentsize < 64 or not shnum:
        raise SystemExit("ELF has no section headers")

    def sh(i):
        return struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize)

    str_sh = sh(shstrndx)
    names = data[str_sh[4]:str_sh[4] + str_sh[5]]
    out = {}
    for i in range(shnum):
        s = sh(i)
        name = names[s[0]:].split(b"\0", 1)[0].decode("utf-8", "replace")
        out[name] = (s[4], s[5], s[9])
    return out


class LineTable:
    def __init__(self, data):
        secs = read_sections(data)
        if ".stab" not in secs or ".stabstr" not in secs:
            raise SystemExit("ELF has no .stab/.stabstr (recompile with hepu-cc -g)")
        stab_off, stab_size, _ = secs[".stab"]
        str_off, str_size, _ = secs[".stabstr"]
        stab = data[stab_off:stab_off + stab_size]
        stabstr = data[str_off:str_off + str_size]

        def s_at(off):
            if off >= len(stabstr):
                return ""
            return stabstr[off:].split(b"\0", 1)[0].decode("utf-8", "replace")

        self.funcs = []  # dict(name, base, file, lines=[(addr,line)])
        cur_file = ""
        cur_func = None
        for i in range(0, len(stab) - 11, 12):
            rec = stab[i:i + 12]
            strx = struct.unpack_from("<I", rec, 0)[0]
            n_type = rec[4]
            n_desc = struct.unpack_from("<H", rec, 6)[0]
            n_value = struct.unpack_from("<I", rec, 8)[0]
            text = s_at(strx)
            if n_type == 0x64:  # N_SO
                if text:
                    cur_file = text
            elif n_type == 0x24:  # N_FUN
                name = text.split(":", 1)[0] if text else ""
                cur_func = {
                    "name": name,
                    "base": n_value,
                    "file": cur_file,
                    "lines": [],
                }
                self.funcs.append(cur_func)
            elif n_type == 0x44 and cur_func is not None:  # N_SLINE
                # TCC stores function-relative offsets in n_value.
                addr = cur_func["base"] + n_value
                cur_func["lines"].append((addr, n_desc))

    def lookup(self, addr):
        cands = [f for f in self.funcs if f["base"] <= addr]
        if not cands:
            return None
        func = max(cands, key=lambda f: f["base"])
        lines = [ln for ln in func["lines"] if ln[0] <= addr]
        line = max(lines, key=lambda x: x[0])[1] if lines else 0
        return func["name"], func["file"], line


def parse_addr(s):
    s = s.strip()
    return int(s, 16) if s.lower().startswith("0x") else int(s, 0)


def main():
    args = sys.argv[1:]
    show_func = False
    if args and args[0] in ("-f", "--functions"):
        show_func = True
        args = args[1:]
    if len(args) < 2:
        raise SystemExit("usage: hepu-addr2line.py [-f] <elf> <address> [...]")
    data = open(args[0], "rb").read()
    table = LineTable(data)
    rc = 0
    for a in args[1:]:
        r = table.lookup(parse_addr(a))
        if not r:
            if show_func:
                print("??")
            print("??:0")
            rc = 1
            continue
        name, path, line = r
        if show_func:
            print(name or "??")
        print("%s:%d" % (path or "??", line))
    return rc


if __name__ == "__main__":
    sys.exit(main())
