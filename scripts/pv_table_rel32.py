#!/usr/bin/env python3
# pv_table_rel32.py -- make a pre-5.11 ARM object's .pv_table self-relative
#
# Usage: scripts/pv_table_rel32.py <object.o>    (edits it in place)
#
# An ARM kernel built with ARM_PATCH_PHYS_VIRT patches every inlined
# __pa()/__va() at load time; the object lists those instructions in
# .pv_table. Up to 5.10 each entry was the instruction's absolute address
# (".long 1b", an R_ARM_ABS32 relocation). Linux 5.11 made them
# self-relative (".long 1b - .") and fixup_pv_table() now adds the entry's
# own address, so a 4.9 blob's module crashes the loader in
# __fixup_a_pv_table.
#
# In a REL section the addend sits in the section contents, so turning each
# R_ARM_ABS32 (S + A) into R_ARM_REL32 (S + A - P) yields exactly the
# self-relative entry. The instructions themselves need nothing: 4.9's
# single "add/sub rd, rn, #0x81000000" is the first of 7.0's two-instruction
# stub, and the second (offset bits 23:16) is always zero where 4.9 could
# run, since 4.9 required the phys/virt offset to be 16 MiB aligned.
#
# Objects without .rel.pv_table are left untouched.
import struct
import sys

R_ARM_ABS32 = 2
R_ARM_REL32 = 3


def main(path):
    with open(path, "rb") as f:
        elf = bytearray(f.read())
    if elf[:4] != b"\x7fELF" or elf[4] != 1 or elf[5] != 1:
        sys.exit(f"{path}: not a 32-bit little-endian ELF")
    e_shoff, = struct.unpack_from("<I", elf, 0x20)
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", elf, 0x2E)

    def shdr(i):
        return struct.unpack_from("<10I", elf, e_shoff + i * e_shentsize)

    strtab_off = shdr(e_shstrndx)[4]

    def name(off):
        end = elf.index(b"\0", strtab_off + off)
        return elf[strtab_off + off:end].decode()

    changed = 0
    for i in range(e_shnum):
        sh_name, sh_type, _, _, sh_offset, sh_size, _, _, _, sh_entsize = shdr(i)
        if name(sh_name) == ".rela.pv_table":
            sys.exit(f"{path}: .rela.pv_table not supported")
        if name(sh_name) != ".rel.pv_table":
            continue
        for off in range(sh_offset, sh_offset + sh_size, sh_entsize or 8):
            r_offset, r_info = struct.unpack_from("<II", elf, off)
            rtype = r_info & 0xFF
            if rtype == R_ARM_REL32:
                continue
            if rtype != R_ARM_ABS32:
                sys.exit(f"{path}: unexpected .pv_table relocation type {rtype}")
            struct.pack_into("<I", elf, off + 4, (r_info & ~0xFF) | R_ARM_REL32)
            changed += 1
    if changed:
        with open(path, "wb") as f:
            f.write(elf)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__ if __doc__ else "usage: pv_table_rel32.py <object.o>")
    main(sys.argv[1])
