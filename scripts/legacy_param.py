#!/usr/bin/env python3
# legacy_param.py -- rewrite a pre-4.2 module object's __param table for a
#                    modern kernel
#
# Usage: scripts/legacy_param.py OBJCOPY "CC AFLAGS" LD in.o out.o
#
# The kernel parses a module's parameters straight from its __param section,
# before any of the module's code runs, so a vendor blob built for 3.0 cannot
# be helped at run time: its 16-byte struct kernel_param
#     { name, ops, u16 perm, u16 flags, arg }
# (3.18: u16 perm, s8 level, u8 flags; still 16 bytes, no mod)
# is not the 20-byte one a modern kernel reads
#     { name, mod, ops, u16 perm, s8 level, u8 flags, arg }
# and "insmod open_mmz mmz=..." oopses in parse_args().
#
# This rewrites the table. Each entry's name/ops/arg relocation target is
# given a global alias symbol in the blob (objcopy --add-symbol), the old
# section goes, and a small assembler file emits the modern entries against
# those aliases -- mod = __this_module, level = -1 as module_param() sets it,
# flags = 0 (3.0's KPARAM_ISBOOL has no modern meaning). ld -r merges it
# back into one object. The ops (param_ops_int, ...) are the kernel's own and
# kparam_string/kparam_array kept their layout.
#
# An object without __param is copied unchanged.
import struct
import subprocess
import sys
import os

KP_SIZE, KP_NAME, KP_OPS, KP_PERM, KP_ARG = 16, 0, 4, 8, 12  # 3.0 layout


def elf_parse(data):
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        sys.exit("legacy_param.py: not a 32-bit little-endian ELF")
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x2E)
    secs = []
    for i in range(shnum):
        f = struct.unpack_from("<10I", data, shoff + i * shentsize)
        secs.append(dict(name=f[0], type=f[1], offset=f[4], size=f[5],
                         link=f[6], info=f[7], entsize=f[9]))
    strt = secs[shstrndx]["offset"]

    def cstr(base, off):
        return data[base + off:data.index(b"\0", base + off)].decode()

    for s in secs:
        s["name"] = cstr(strt, s["name"])
    return secs, cstr


def main(objcopy, cc, ld, src, dst):
    data = open(src, "rb").read()
    secs, cstr = elf_parse(data)
    byname = {s["name"]: (i, s) for i, s in enumerate(secs)}
    if "__param" not in byname:
        open(dst, "wb").write(data)
        return
    pidx, psec = byname["__param"]
    if psec["size"] % KP_SIZE:
        sys.exit(f"legacy_param.py: {src}: __param size {psec['size']} "
                 f"is not a multiple of {KP_SIZE}")
    rel = next((s for s in secs if s["type"] == 9 and s["info"] == pidx), None)
    symtab = secs[rel["link"]] if rel else next(s for s in secs if s["type"] == 2)
    strtab = secs[symtab["link"]]

    def sym(i):
        o = symtab["offset"] + i * 16
        n, val, _, info, _, shndx = struct.unpack_from("<IIIBBH", data, o)
        return cstr(strtab["offset"], n), val, info >> 4, info & 15, shndx

    relocs = {}
    if rel:
        for o in range(rel["offset"], rel["offset"] + rel["size"], 8):
            r_off, r_info = struct.unpack_from("<II", data, o)
            if r_info & 0xFF != 2:  # R_ARM_ABS32
                sys.exit(f"legacy_param.py: {src}: relocation type "
                         f"{r_info & 0xFF} in __param")
            relocs[r_off] = r_info >> 8

    mod = os.path.basename(src).split(".")[0].replace("-", "_")
    adds, lines = [], ["\t.section __param,\"a\"", "\t.balign 4"]

    def target(entry, field):
        off = entry * KP_SIZE + field
        addend, = struct.unpack_from("<I", data, psec["offset"] + off)
        if off not in relocs:
            return str(addend)
        name, val, bind, typ, shndx = sym(relocs[off])
        if shndx == 0 or (bind != 0 and typ != 3):  # undefined or global
            return f"{name} + {addend}" if addend else name
        alias = f"__legacy_param_{mod}_{entry}_{field}"
        adds.append(f"--add-symbol={alias}="
                    f"{secs[shndx]['name']}:{val + addend},global")
        return alias

    for e in range(psec["size"] // KP_SIZE):
        perm, = struct.unpack_from("<H", data,
                                   psec["offset"] + e * KP_SIZE + KP_PERM)
        lines += [f"\t.long {target(e, KP_NAME)}",
                  "\t.long __this_module",
                  f"\t.long {target(e, KP_OPS)}",
                  f"\t.short {perm}",
                  "\t.byte 0xff",  # level -1
                  "\t.byte 0",
                  f"\t.long {target(e, KP_ARG)}"]

    tmp1, asm, pobj = dst + ".noparam", dst + ".param.S", dst + ".param.o"
    subprocess.run([objcopy] + adds + ["--remove-section=__param",
                    "--remove-section=.rel__param", src, tmp1], check=True)
    open(asm, "w").write("\n".join(lines) + "\n")
    subprocess.run(cc.split() + ["-c", asm, "-o", pobj], check=True)
    subprocess.run([ld, "-r", tmp1, pobj, "-o", dst], check=True)
    for f in (tmp1, asm, pobj):
        os.remove(f)


if __name__ == "__main__":
    if len(sys.argv) != 6:
        sys.exit("usage: legacy_param.py OBJCOPY 'CC AFLAGS' LD in.o out.o")
    main(*sys.argv[1:])
