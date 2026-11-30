#!/usr/bin/env python3
"""给 HepuOS 64 位内核模块 (.o/ET_REL) 追加 P0-6 签名 trailer。

用法:
  python3 tools/sign_kmod.py module.o module.ko \
      --key module_priv.pem --pubkey /path/module_pubkey.der

生成:
  module.ko                 原始 ELF + 300B trailer
  module_pubkey.der         PKCS#1 RSAPublicKey DER（放进 /etc/hepu/module_pubkey.der）

签名 = RSA-2048 PKCS#1 v1.5 + SHA-256（openssl dgst -sha256 -sign）。
内核只接受带有效 trailer、摘要一致且签名通过信任锚校验的模块。
"""
import argparse
import hashlib
import pathlib
import struct
import subprocess
import sys
import tempfile

MAGIC = 0x47534D4B  # KMSG
VERSION = 1
RSA_BYTES = 256
TRAILER_SIZE = 4 + 4 + 4 + 32 + RSA_BYTES


def fail(msg: str) -> "NoReturn":
    print(f"sign_kmod: {msg}", file=sys.stderr)
    raise SystemExit(1)


def main() -> int:
    ap = argparse.ArgumentParser(description="HepuOS kmod 签名工具")
    ap.add_argument("object", help="输入 ELF64 ET_REL .o")
    ap.add_argument("output", help="输出签名后的 .ko")
    ap.add_argument("--key", required=True, help="RSA 私钥 PEM")
    ap.add_argument("--pubkey", help="同时导出 PKCS#1 RSAPublicKey DER")
    args = ap.parse_args()

    obj = pathlib.Path(args.object)
    out = pathlib.Path(args.output)
    body = obj.read_bytes()
    if len(body) < 64 or body[:4] != b"\x7fELF":
        fail("输入不是 ELF")
    if struct.unpack_from("<H", body, 16)[0] != 1:
        fail("输入不是 ET_REL")
    if struct.unpack_from("<H", body, 18)[0] != 62:
        fail("输入不是 x86-64")

    digest = hashlib.sha256(body).digest()
    with tempfile.TemporaryDirectory(prefix="hepu-kmod-sign-") as td:
        sig_path = pathlib.Path(td) / "sig.bin"
        cmd = [
            "openssl", "dgst", "-sha256", "-sign", args.key,
            "-out", str(sig_path), str(obj),
        ]
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        if proc.returncode != 0:
            fail("openssl 签名失败: " + (proc.stderr.strip() or proc.stdout.strip()))
        sig = sig_path.read_bytes()
    if len(sig) != RSA_BYTES:
        fail(f"签名长度 {len(sig)} != {RSA_BYTES}（请用 RSA-2048 私钥）")

    trailer = struct.pack("<III", MAGIC, VERSION, RSA_BYTES) + digest + sig
    if len(trailer) != TRAILER_SIZE:
        fail("内部 trailer 长度错误")
    out.write_bytes(body + trailer)
    out.chmod(0o644)

    if args.pubkey:
        pub = pathlib.Path(args.pubkey)
        proc = subprocess.run(
            ["openssl", "rsa", "-in", args.key, "-RSAPublicKey_out",
             "-outform", "DER", "-out", str(pub)],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        if proc.returncode != 0:
            fail("导出公钥失败: " + (proc.stderr.strip() or proc.stdout.strip()))
        pub.chmod(0o644)
        print(f"pubkey: {pub} ({pub.stat().st_size} B, sha256={hashlib.sha256(pub.read_bytes()).hexdigest()})")

    print(f"body:   {obj} ({len(body)} B, sha256={digest.hex()})")
    print(f"signed: {out} ({len(body) + TRAILER_SIZE} B, trailer={TRAILER_SIZE} B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
