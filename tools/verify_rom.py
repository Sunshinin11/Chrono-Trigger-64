#!/usr/bin/env python3
"""
Verify N64 .z64 ROM packaging for real hardware (IPL3 + TOC0 + 256B-aligned ELF).
Fails the build with exit code 1 if any check fails.
"""
import hashlib
import struct
import sys

def main():
    path = sys.argv[1] if len(sys.argv) > 1 else "ct64.z64"
    with open(path, "rb") as f:
        data = f.read()

    size = len(data)
    if size < 0x101000:
        print(f"FAIL: ROM too small ({size} bytes)")
        sys.exit(1)
    if size % 256 != 0:
        print(f"FAIL: ROM size {size} is not 256-byte aligned")
        sys.exit(1)
    if size > 60 * 1024 * 1024:
        print(f"FAIL: ROM size {size} exceeds 60 MiB working ceiling")
        sys.exit(1)

    if data[0:4] != b"\x80\x37\x12\x40":
        print(f"FAIL: Bad N64 PI header magic: {data[0:4].hex(' ')}")
        sys.exit(1)

    toc_off = data.find(b"TOC0")
    if toc_off < 0:
        print("FAIL: TOC0 not found in ROM (n64tool --toc missing?)")
        sys.exit(1)

    # First TOC0 entry is at toc_off + 0x10: u32 be offset, u32 be size, char name[...]
    toc_elf_off, toc_elf_sz = struct.unpack_from(">II", data, toc_off + 0x10)
    if toc_elf_off % 256 != 0:
        print(f"FAIL: TOC0 ELF offset 0x{toc_elf_off:X} is NOT 256-byte aligned!")
        sys.exit(1)

    if data[toc_elf_off : toc_elf_off + 4] != b"\x7fELF":
        print(f"FAIL: ELF magic (7F 45 4C 46) not found at TOC0 declared offset 0x{toc_elf_off:X} (got {data[toc_elf_off:toc_elf_off+4].hex(' ')})")
        sys.exit(1)

    sha256 = hashlib.sha256(data).hexdigest()
    print(f"[VERIFY_ROM] OK: {path}")
    print(f"  Size          : {size:,} bytes ({size / 1048576:.2f} MiB, mod 16384 = {size % 16384})")
    print(f"  SHA-256       : {sha256}")
    print(f"  TOC0 offset   : 0x{toc_off:X}")
    print(f"  TOC0 ELF decl : 0x{toc_elf_off:X} (size {toc_elf_sz:,} B, 256B aligned: True, magic 7F454C46 verified)")

if __name__ == "__main__":
    main()
