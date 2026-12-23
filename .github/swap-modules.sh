#!/bin/sh
# swap-modules.sh <modules.tar> <rootfs dir>
#
# Replace the modules in an unpacked OpenIPC rootfs with the same ones from
# <modules.tar>, the lib/modules tree the hisilicon-opensdk package installed
# in this build. Files the image does not have are left out: the package tree
# also holds modules firmware drops for lack of room, and an initrd is RAM.
#
# A module of ours that the image has and this build does not is removed. Left
# in, the boot would load the release's copy and pass without the module this
# change removed or renamed.
set -eu

tar=$(realpath "$1")
cd "$2"
new=$(mktemp -d)
trap 'rm -rf "$new"' EXIT
tar xf "$tar" -C "$new"

n=0
for ko in $(cd "$new" && find lib/modules -name '*.ko'); do
	if [ -f "$ko" ]; then
		cat "$new/$ko" >"$ko"
		n=$((n + 1))
	fi
done
# The kernel release is in the path, so an image of another kernel matches
# nothing.
[ "$n" -ge 10 ] || { echo "FAIL: only $n of this build's modules are in the image" >&2; exit 1; }
echo "swapped $n modules"

for ko in $(find lib/modules -path '*/hisilicon/*.ko' -o -path '*/goke/*.ko' -o -name 'open_*.ko'); do
	[ -f "$new/$ko" ] && continue
	case $ko in
	*/camhi-motor.ko) continue ;; # firmware's motors package, not ours
	esac
	rm "$ko"
	echo "removed $ko: this build has no such module"
done
