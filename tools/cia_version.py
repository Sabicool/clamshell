#!/usr/bin/env python3
"""Writes the title version into a CIA's ticket and TMD.

  python3 tools/cia_version.py clamshell.cia 0.8.0

makerom 0.19.0 drops -minor/-micro (its own VER_MINOR macro, 19, shadows the
index it stores them at), so FBI and the HOME Menu showed every Clamshell CIA
as 0.0.0. Homebrew CIAs aren't signature-checked, and neither field is hashed
elsewhere in the CIA, so setting them afterwards is safe.
"""
import struct
import sys


def main():
    path, version = sys.argv[1], sys.argv[2]
    major, minor, micro = (int(x) for x in version.split("-")[0].split("."))  # "1.0.0-rc1" -> 1.0.0
    value = ((major << 10) & 0xFC00) | ((minor << 4) & 0x3F0) | (micro & 0xF)
    sig_len = {0x10003: 0x23C, 0x10004: 0x13C, 0x10005: 0x7C}  # signature + padding, after the 4-byte type
    with open(path, "r+b") as f:
        hdr_size, _, _, cert_size, tik_size, tmd_size = struct.unpack("<IHHIII", f.read(20))
        align = lambda n: (n + 63) & ~63
        tik = align(hdr_size) + align(cert_size)
        tmd = tik + align(tik_size)
        for start, field in ((tik, 0xA6), (tmd, 0x9C)):  # ticket version, title version
            f.seek(start)
            (sig_type,) = struct.unpack(">I", f.read(4))
            f.seek(start + 4 + sig_len[sig_type] + field)
            f.write(struct.pack(">H", value))
    print(f"{path}: version {version}")


if __name__ == "__main__":
    main()
