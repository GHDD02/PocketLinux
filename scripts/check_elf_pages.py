#!/usr/bin/env python3
"""Check ARM64 load segment layout for 16 KiB hosts. This is a static check only."""

from pathlib import Path
import stat
import struct
import sys

PAGE = 16384
ELF = struct.Struct("<16sHHIQQQIHHHHHH")
PHDR = struct.Struct("<IIQQQQQQ")


def check(path):
    if not stat.S_ISREG(path.lstat().st_mode):
        return False
    with path.open("rb") as binary:
        header = binary.read(ELF.size)
        if not header.startswith(b"\x7fELF\x02\x01"):
            return False
        _, kind, machine, _, _, offset, _, _, _, size, count, *_ = ELF.unpack(header)
        if machine != 183 or kind not in (2, 3):  # EM_AARCH64, ET_EXEC / ET_DYN
            return False
        if size != PHDR.size or not count:
            raise ValueError(f"{path}: invalid program header table")
        binary.seek(offset)
        end = 0
        for _ in range(count):
            tag, _, file_offset, address, _, _, length, _ = PHDR.unpack(binary.read(size))
            if tag != 1 or length == 0:  # PT_LOAD
                continue
            if (address - file_offset) % PAGE:
                raise ValueError(f"{path}: incompatible PT_LOAD offset at {address:#x}")
            if address // PAGE * PAGE < end:
                raise ValueError(f"{path}: PT_LOAD segments share a 16 KiB page at {address:#x}")
            end = address + length
        return end != 0


if __name__ == "__main__":
    if len(sys.argv) != 2 or not Path(sys.argv[1]).is_dir():
        sys.exit(f"Usage: {sys.argv[0]} ARM64_DIRECTORY")
    total = sum(check(path) for path in Path(sys.argv[1]).rglob("*"))
    if not total:
        sys.exit("No ARM64 executables or shared objects found")
    print(f"[ELF] {total} ARM64 files checked for 16 KiB segment layout")
