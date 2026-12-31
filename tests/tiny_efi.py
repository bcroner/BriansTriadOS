#!/usr/bin/env python3
"""Writes a tiny ARM64 UEFI program that prints a line and then waits. usage: tiny_efi.py <out.efi>"""
import struct
import sys

code = struct.pack("<5I", 0xF9402020, 0xF9400402, 0x10000061, 0xD63F0040, 0x14000000)
#                  ConOut = st[64]  OutputString   text = pc+12  call it     loop
code += "TRIADOS BOOT OK\r\n\0".encode("utf-16-le")
text = code.ljust(0x200, b"\0")
reloc = struct.pack("<II", 0x1000, 12) + b"\0" * 4  # firmware insists on a relocation table
reloc = reloc.ljust(0x200, b"\0")
dos = b"MZ".ljust(0x3C, b"\0") + struct.pack("<I", 0x40)
coff = b"PE\0\0" + struct.pack("<HHIIIHH", 0xAA64, 2, 0, 0, 0, 0xF0, 0x0022)
opt = struct.pack("<HBBIIIII", 0x20B, 0, 0, 0x200, 0x200, 0, 0x1000, 0x1000)
opt += struct.pack("<QII", 0, 0x1000, 0x200) + b"\0" * 16
opt += struct.pack("<IIIHH", 0x3000, 0x200, 0, 10, 0x100) + struct.pack("<QQQQII", 1 << 20, 1 << 12, 1 << 20, 1 << 12, 0, 16)
dirs = [(0, 0)] * 16
dirs[5] = (0x2000, 12)
opt += b"".join(struct.pack("<II", *d) for d in dirs)
sec = struct.pack("<8sIIIIIIHHI", b".text", 0x200, 0x1000, 0x200, 0x200, 0, 0, 0, 0, 0x60000020)
sec += struct.pack("<8sIIIIIIHHI", b".reloc", 12, 0x2000, 0x200, 0x400, 0, 0, 0, 0, 0x42000040)
assert len(opt) == 0xF0
open(sys.argv[1], "wb").write((dos + coff + opt + sec).ljust(0x200, b"\0") + text + reloc)
