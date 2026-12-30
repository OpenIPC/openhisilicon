#!/usr/bin/env python3
"""Pick the CI jobs a change needs.

  ci-select.py --all                 every row (schedule, workflow_dispatch)
  ci-select.py --diff <base> <head>  what changed between two commits
  ci-select.py --files               changed paths on stdin, one per line

Prints key=value lines for $GITHUB_OUTPUT: `build` and `boot` are matrix
`include` lists as JSON, the rest are true/false switches for whole jobs.

A path is mapped to the families that build it, in this order:
  - it names a family (kernel/obj/hi3516cv300/..., libraries/sensor/<f>/...):
    that family, and any whose .kbuild names it too, since some families
    borrow another's sources (hi3535 takes wdt/hi3520dv200);
  - it is in a kernel/ directory that .kbuild files name: those families;
  - otherwise it is shared, or not understood: everything.
So a mistake here is meant to cost runner time, not coverage. What slips
through anyway is caught by the weekly run, which builds every row.
"""
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

V4 = {"hi3516ev200", "gk7205v200"}

# The SDK builds. `platform` names the row (and the per-platform checks in
# build.yml key on it); `family` is the CHIPARCH it builds, where that differs.
BUILD = [
    dict(platform="hi3516ev200", board="hi3516ev200_lite"),
    dict(platform="gk7205v200", board="gk7205v200_lite"),
    dict(platform="hi3516cv500", board="hi3516cv500_ultimate"),
    dict(platform="hi3516cv200", board="hi3516cv200_lite"),
    dict(platform="hi3516cv300", board="hi3516cv300_lite"),
    dict(platform="hi3516cv100", board="hi3516cv100_lite"),
    dict(platform="hi3516av100", board="hi3516av100_lite"),
    dict(platform="hi3519v101", board="hi3519v101_lite"),
    dict(platform="hi3519dv500", board="hi3519dv500_ultimate"),
    # The cv6xx kernel has CONFIG_CMA=y: open_mmz must link against what it
    # exports (openhisilicon#275), so modpost's "undefined!" fails this row.
    dict(platform="hi3516cv6xx", board="hi3516cv6xx_ultimate",
         strict_symbols=True, qemu_machine="hi3516cv610"),
    # strict_symbols on the rest of the vendor-kernel rows added together with
    # the selection: each built clean, so an unresolved import is a regression.
    dict(platform="gk7205v500", board="gk7205v500_lite", strict_symbols=True),
    # The other prebuilt set of that family (XM_SET=V200).
    dict(platform="gk7205v500", board="gk7201v200_lite", strict_symbols=True),
    dict(platform="gk7206v100", board="gk7206v100_lite", strict_symbols=True),
    dict(platform="hi3520dv200", board="hi3520dv200_lite", strict_symbols=True),
    dict(platform="hi3521a", board="hi3521a_ultimate", strict_symbols=True),
    # HI3521A_DIE=hi3531a: only the source drivers that fit that die.
    dict(platform="hi3521a", board="hi3531a_ultimate", strict_symbols=True),
    dict(platform="hi3521dv100", board="hi3521dv100_lite", strict_symbols=True),
    dict(platform="hi3521v100", board="hi3521v100_lite", strict_symbols=True),
    dict(platform="hi3535", board="hi3535_lite", strict_symbols=True),
    dict(platform="hi3536cv100", board="hi3536cv100_lite", strict_symbols=True),
    dict(platform="hi3536v100", board="hi3536v100_ultimate", strict_symbols=True),
    # Kernel modules only, built against the kernel firmware configures.
    dict(platform="hi3536dv100", board="hi3536dv100_ultimate", kmod_only=True),
    # Of the hi3516ev200 family, with a kernel of its own: it has tracing on,
    # so the family's other modules oops on it, and it is what the boot row
    # below needs.
    dict(platform="hi3516ev300", board="hi3516ev300_lite", family="hi3516ev200"),
    dict(platform="hi3516ev300", board="hi3516ev300_neo", kernel="7.0",
         family="hi3516ev200"),
    dict(platform="hi3516cv500", board="hi3516av300_neo", kernel="7.0"),
    dict(platform="hi3516cv300", board="hi3516cv300_neo", kernel="7.0"),
    dict(platform="hi3519v101", board="hi3516av200_neo", kernel="7.0"),
    dict(platform="hi3516cv200", board="hi3516cv200_neo", kernel="7.0"),
    dict(platform="hi3516av100", board="hi3516av100_neo", kernel="7.0"),
    dict(platform="hi3516cv100", board="hi3516cv100_neo", kernel="7.0"),
]

# The QEMU boots. `board` is the BUILD row whose modules replace the ones in
# the image; `firmware` and `variant` (default lite) name the OpenIPC release
# image they go into, `machine` the qemu-hisilicon model that boots it.
BOOT = [
    dict(board="hi3516cv100_lite", machine="hi3516cv100", firmware="hi3516cv100", mem="64M",
         append="console=ttyAMA0,115200 mem=64M root=/dev/ram0 rootfstype=squashfs"),
    # cv200/av100/cv300/3519v101: cap kernel mem= at 32M so it ends at
    # 0x82000000, where the qemu-hisilicon machine emulator appends the
    # MMZ region in cmdline (mmz=...,0x82000000,N). Previously these
    # rows passed mem=<full QEMU RAM>, and the kernel range overlapped
    # MMZ. The legacy MMZ allocator silently tolerated the overlap
    # until OpenIPC/openhisilicon#73 made it return -ENODEV when every
    # configured zone is rejected; with that strict check + post-#2059
    # firmware where load_hisilicon no longer exits before insmod, the
    # overlap surfaces as "insmod: can't insert 'mmz.ko': No such
    # device". 32M kernel = production OS/MMZ split for V1/V2/V2A/V3A.
    dict(board="hi3516cv200_lite", machine="hi3516cv200", firmware="hi3516cv200", mem="64M",
         append="console=ttyAMA0,115200 mem=32M root=/dev/ram0 rootfstype=squashfs"),
    # av100 gates again. Its remove_detect rmmod'ed the installed
    # filenames rather than the names the open_* builds register as;
    # OpenIPC/firmware#2486 unloads by either, and the row has booted
    # with no "rmmod: can't unload" since.
    dict(board="hi3516av100_lite", machine="hi3516av100", firmware="hi3516av100", mem="256M",
         append="console=ttyAMA0,115200 mem=32M root=/dev/ram0 rootfstype=squashfs"),
    dict(board="hi3516cv300_lite", machine="hi3516cv300", firmware="hi3516cv300", mem="128M", min_modules=20,
         append="console=ttyAMA0,115200 mem=32M root=/dev/ram0 rootfstype=squashfs"),
    dict(board="hi3519v101_lite", machine="hi3519v101", firmware="hi3519v101", mem="64M",
         append="console=ttyAMA0,115200 mem=32M root=/dev/ram0 rootfstype=squashfs"),
    # Firmware publishes no hi3516cv500 lite image any more, only ultimate.
    dict(board="hi3516cv500_ultimate", machine="hi3516cv500", firmware="hi3516cv500", variant="ultimate", mem="128M",
         append="console=ttyAMA0,115200 earlyprintk mem=128M root=/dev/ram0 rootfstype=squashfs"),
    # ev200/gk7205v200 (V4 lite, mmz_allocator=hisi): open_rgn.ko
    # oopses in RGN_Init while load_hisilicon inserts it, so late
    # init never finishes (#227). Everything still gates except the
    # late-init checks, which report a warning until that is fixed.
    dict(board="hi3516ev200_lite", machine="hi3516ev200", firmware="hi3516ev200", mem="128M", known_late_init_failure="open_rgn RGN_Init oops (#227)",
         append="console=ttyAMA0,115200 earlyprintk mem=96M root=/dev/ram0 rootfstype=squashfs mmz_allocator=hisi mmz=anonymous,0,0x46000000,32M"),
    # gk7205v200 boots the layout real boards ship: 64 MB of DDR,
    # mem=32M, the MMZ in the other 32M. The image has no U-Boot
    # environment, so load_goke takes its totalmem default of 64M, and
    # since OpenIPC/firmware#2623 it trusts the kernel's mem= over osmem;
    # mem=96M on 128M then reads as more OS memory than the board has.
    dict(board="gk7205v200_lite", machine="gk7205v200", firmware="gk7205v200", mem="64M", known_late_init_failure="open_rgn RGN_Init oops (#227)",
         append="console=ttyAMA0,115200 earlyprintk mem=32M root=/dev/ram0 rootfstype=squashfs mmz_allocator=hisi mmz=anonymous,0,0x42000000,32M"),
    # hi3516ev300_neo board (V4 + CMA). The bootargs match what the
    # production U-Boot passes: mem=<totalmem> with mmz_allocator=cma
    # and the MMZ chunk CMA-reserved within that range. The cmdline
    # exercises the load_hisilicon mem=/totalmem split logic that
    # OpenIPC/firmware#2059 tracks.
    dict(board="hi3516ev300_lite", machine="hi3516ev300", firmware="hi3516ev300", mem="128M", min_modules=5,
         append="console=ttyAMA0,115200 panic=20 mem=128M root=/dev/ram0 rootfstype=squashfs mmz_allocator=cma mmz=anonymous,0,0x42000000,96M"),
    # ev300_neo itself, with its modules loaded: it hung in open_sys.ko on
    # every camera (OpenIPC/firmware#3399) while only the lite image booted
    # here. The emulator stops at a block whose clock is off, as silicon does.
    dict(board="hi3516ev300_neo", machine="hi3516ev300", variant="neo", firmware="hi3516ev300", mem="128M", min_modules=30,
         append="console=ttyAMA0,115200 panic=20 mem=128M root=/dev/ram0 rootfstype=squashfs mmz_allocator=cma mmz=anonymous,0,0x42000000,96M"),
    # cv200_neo (V2 / ARM926EJ-S, Linux 7.0). Builds from
    # openhisilicon main carrying the open_v2_shim re-exports
    # (do_gettimeofday, init_timer_key, register_sysctl_table,
    # printk, etc.) for the 4.9-compiled blobs. Tarball
    # `openipc.hi3516cv200-nor-neo.tgz` is published by the
    # firmware nightly (OpenIPC/firmware#2124). Boots to login,
    # eth0 gets DHCP from SLIRP, no Oops/panic. load_hisilicon
    # doesn't load HiSi blobs on neo (kernel-version path
    # mismatch — separate firmware-side follow-up), so we don't
    # set min_modules here.
    dict(board="hi3516cv200_neo", machine="hi3516cv200", variant="neo", firmware="hi3516cv200", mem="64M",
         append="console=ttyAMA0,115200 mem=32M root=/dev/ram0 rootfstype=squashfs"),
    # av100_neo (V2A / Cortex-A7, Linux 7.0). Same shape as
    # cv200_neo but using mainline hi3516av100 SoC support +
    # hisi_higmac ethernet driver from openipc/linux#44.
    # Tarball `openipc.hi3516av100-nor-neo.tgz` from firmware
    # nightly. Same login + DHCP + ping coverage; no module
    # count assertion (same reason as cv200_neo).
    dict(board="hi3516av100_neo", machine="hi3516av100", variant="neo", firmware="hi3516av100", mem="256M",
         append="console=ttyAMA0,115200 mem=32M root=/dev/ram0 rootfstype=squashfs"),
    # av200_neo (V3A / Cortex-A7 in QEMU; real silicon is A17+A7
    # big.LITTLE distinguished from v101 only by SCSYSID0 sub-variant
    # byte). Kernel 7.0 with the open_v3a_shim re-exports landed in
    # openhisilicon#188 + the legacy __ksymtab_* preservation fix in
    # #190. Firmware-side target is OpenIPC/firmware#2137 — tarball
    # openipc.hi3516av200-nor-neo.tgz is published by the firmware
    # nightly. mem=128M to match the V3A osmem/totalmem split
    # load_hisilicon uses (kernel 0x80000000+128M, MMZ at
    # 0x88000000+384M); higher mem= overlaps MMZ and trips
    # `MMZ conflict to kernel memory` on insmod.
    dict(board="hi3516av200_neo", machine="hi3516av200", variant="neo", firmware="hi3516av200", mem="256M",
         append="console=ttyAMA0,115200 mem=128M root=/dev/ram0 rootfstype=squashfs"),
]


def family(row):
    return row.get("family", row["platform"])


def kbuild_texts():
    """{family: its .kbuild without comments}, shared fragments inlined."""
    def code(p):
        return re.sub(r"(?m)#.*$", "", p.read_text())
    files = {p.stem: code(p) for p in (ROOT / "kernel").glob("*.kbuild")}
    # Kbuild less its dispatcher, which names every family: the last `else`
    # after the .kbuild includes is the V4 pair's, and what precedes the
    # dispatcher applies to all and maps to everything as "Kbuild" anyway.
    generic = code(ROOT / "kernel/Kbuild").rpartition(".kbuild\nelse\n")[2]
    fams = {f: t for f, t in files.items() if re.match(r"(hi|gk)\d", f)}
    for f in fams:
        for name, text in files.items():
            if name not in fams and f"{name}.kbuild" in fams[f]:
                fams[f] += text
    # The V4 pair has no .kbuild: it takes Kbuild's last branch, which
    # includes the per-module Kbuild files.
    for f in V4:
        fams[f] = generic + "".join(
            code(ROOT / "kernel" / m) for m in re.findall(r"\$\(src\)/(\w[\w-]*/Kbuild)", generic))
    return fams


KBUILD = kbuild_texts()
FAMILIES = set(KBUILD)
ALL = None  # "every family"


def naming(word):
    """Families whose .kbuild names `word` as a whole path component."""
    pat = re.compile(r"(?<![\w-])" + re.escape(word) + r"(?![\w-])")
    return {f for f, t in KBUILD.items() if pat.search(t)}


def families_of(path):
    """The families that build `path`: a set (maybe empty), or ALL."""
    p = path.split("/")
    if path.startswith("libraries/"):
        if p[1] == "sensor" and len(p) > 3:
            if p[2] == "compat":
                return {"gk7205v500"}
            # sensor/gk7205v200 links to hi3516ev200, whose drivers
            # gk7205v500 builds as well.
            return V4 | {"gk7205v500"} if p[2] in V4 else {p[2]} & FAMILIES or ALL
        # nnie_neo is hi3516cv500's; it and ive_neo take mpi_neo's headers.
        if p[1] in ("ive_neo", "ivp_neo", "mpi_neo", "nnie_neo"):
            return V4 | {"hi3516cv500"}
        if p[1] == "xmedia_npu":
            return {"gk7205v500"}
    named = {f for f in FAMILIES if any(f in part for part in p)}
    if named:
        out = set(named)
        for f in named:
            out |= naming(f)
        return out
    if p[0] == "kernel" and len(p) > 2 and p[1] not in ("compat", "include", "ext_inc"):
        return naming(p[1]) or ALL
    if p[0] == "kernel" and path.endswith(".kbuild"):
        return naming(p[1]) or ALL
    if p[0] == "scripts":
        return naming(p[-1]) or ALL
    return ALL


def select(paths):
    # fams: families to build; kfams: those whose modules changed, which is
    # what a boot tests.
    fams, kfams, sw = set(), set(), dict(libs=False, samples=False, ive=False, nnie=False, bootrom=False)
    boot_all = False

    def everything():
        nonlocal fams, boot_all
        fams, boot_all = ALL, True
        for k in sw:
            sw[k] = True

    for path in paths:
        top = path.split("/")[0]
        if path.endswith(".md") or top == "docs" or path in (
                "LICENSE", ".gitignore", ".clang-format"):
            continue
        if top == "bootrom":
            sw["bootrom"] = True
            continue
        if top == "samples":
            sw["samples"] = True
            continue
        if top == ".github":
            if path == ".github/fetch-firmware.sh":
                boot_all = sw["ive"] = sw["nnie"] = True
                add = {"hi3516cv6xx"}
            elif path == ".github/swap-modules.sh":
                boot_all = True
                add = set()
            elif path == ".github/qemu-load-modules.sh":
                add = {"hi3516cv6xx"}
            elif path.startswith(".github/expected/"):
                add = {f for f in FAMILIES if f in path} or ALL
            else:
                everything()
                break
        else:
            add = families_of(path)
        if top == "libraries" and not path.startswith("libraries/sensor/"):
            sw["libs"] = sw["samples"] = True
        if "ive_neo/" in path:
            sw["ive"] = True
        if "nnie_neo/" in path:
            sw["nnie"] = True
        if add is ALL:
            everything()
            break
        fams |= add
        if top != "libraries":
            kfams |= add

    build = [r for r in BUILD if fams is ALL or family(r) in fams]
    boards = {r["board"] for r in build}
    kboards = {r["board"] for r in BUILD if family(r) in kfams}
    boot = [r for r in BOOT if boot_all or r["board"] in kboards]
    # A boot row takes its modules from its board's build.
    need = {r["board"] for r in boot} - boards
    build += [r for r in BUILD if r["board"] in need]
    booted = {r["board"] for r in boot}
    build = [dict(r, boot=True) if r["board"] in booted else r for r in build]
    return build, boot, sw


def main(argv):
    if argv == ["--all"]:
        paths = [".github/workflows/build.yml"]
    elif argv == ["--files"]:
        paths = sys.stdin.read().split("\n")
    elif len(argv) == 3 and argv[0] == "--diff":
        # --no-renames: a file moved between families concerns both.
        paths = subprocess.run(
            ["git", "-C", ROOT, "diff", "--name-only", "--no-renames", "-z", argv[1], argv[2]],
            check=True, capture_output=True, text=True).stdout.split("\0")
    else:
        sys.exit(__doc__)
    paths = [p for p in paths if p]
    build, boot, sw = select(paths)
    print("build=" + json.dumps(build))
    print("boot=" + json.dumps(boot))
    for k, v in sw.items():
        print(f"{k}={str(v).lower()}")
    print(f"{len(paths)} changed files: {len(build)} builds "
          f"({' '.join(r['board'] for r in build) or 'none'}), {len(boot)} boots, "
          f"{' '.join(k for k, v in sw.items() if v) or 'no other jobs'}", file=sys.stderr)


if __name__ == "__main__":
    main(sys.argv[1:])
