#!/usr/bin/env python3
"""Deploy ps5-g29-ffb (wheelpad-ffb.elf + Vice Machine Profile 05) to a PS5 over FTP."""
import argparse
import ftplib
import hashlib
import io
import socket
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ELF_PATH = ROOT / "payload" / "wheelpad-ffb.elf"
PROFILE_PATH = ROOT / "vice-machine" / "05_fsr4_g29_wheel.txt"


def ftp_upload(ftp: ftplib.FTP, remote_path: str, data: bytes) -> None:
    ftp.storbinary(f"STOR {remote_path}", io.BytesIO(data))
    print(f"  uploaded {remote_path} ({len(data)} bytes)")


def main() -> None:
    ap = argparse.ArgumentParser(description="Deploy ps5-g29-ffb to PS5")
    ap.add_argument("--ip", required=True, help="PS5 IP address")
    ap.add_argument("--ftp-port", type=int, default=2121)
    ap.add_argument("--elf-port", type=int, default=9021)
    ap.add_argument("--launch", action="store_true", help="Also send live to elfldr and verify log")
    ap.add_argument("--wait", type=float, default=12.0, help="Seconds to wait before reading log")
    args = ap.parse_args()

    elf = ELF_PATH.read_bytes()
    profile = PROFILE_PATH.read_bytes()
    print(f"wheelpad-ffb.elf: {len(elf)} bytes, sha256={hashlib.sha256(elf).hexdigest()[:16]}")

    ftp = ftplib.FTP()
    ftp.connect(args.ip, args.ftp_port, timeout=10)
    ftp.login()
    for dst in [
        "/data/pldmgr/payloads/local/wheelpad/wheelpad.elf",
        "/data/homebrew/PPSA91290/assets/wheelpad.elf",
        "/data/vice_machine/payloads/wheelpad.elf",
    ]:
        try:
            ftp_upload(ftp, dst, elf)
        except Exception as e:
            print(f"  skipped {dst}: {e}")
    try:
        ftp_upload(ftp, "/data/vice_machine/profiles/05_fsr4_g29_wheel.txt", profile)
    except Exception as e:
        print(f"  skipped Vice Machine profile: {e}")
    ftp.quit()

    if args.launch:
        with socket.create_connection((args.ip, args.elf_port), timeout=5) as s:
            s.sendall(elf)
        print(f"Sent wheelpad-ffb.elf live to {args.ip}:{args.elf_port}; waiting {args.wait:.0f}s...")
        time.sleep(args.wait)
        ftp = ftplib.FTP()
        ftp.connect(args.ip, args.ftp_port, timeout=10)
        ftp.login()
        for path in ["/data/wheelprobe/wheelpad.txt", "/data/wheelprobe/ffb.conf"]:
            buf = io.BytesIO()
            ftp.retrbinary(f"RETR {path}", buf.write)
            print(f"\n=== {path} ===")
            print(buf.getvalue().decode("utf-8", "replace"))
        ftp.quit()


if __name__ == "__main__":
    main()
