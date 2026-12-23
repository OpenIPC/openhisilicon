#!/bin/sh
# swap-modules.sh <modules.tar> <rootfs dir>
#
# Replace the modules in an unpacked OpenIPC rootfs with the same ones from
# <modules.tar>, the lib/modules tree the hisilicon-opensdk package installed
# in this build. Only files the image has are replaced: the package tree also
# holds modules firmware drops for lack of room, and an initrd is RAM.
set -eu

tar=$(realpath "$1")
cd "$2"
new=$(mktemp -d)
trap 'rm -rf "$new"' EXIT
tar xf "$tar" -C "$new"

n=0
missing=
for ko in $(cd "$new" && find lib/modules -name '*.ko'); do
	if [ -f "$ko" ]; then
		cat "$new/$ko" >"$ko"
		n=$((n + 1))
	fi
done
# The kernel release is in the path, so an image of another kernel matches
# nothing; and what the image keeps in the vendor directory all comes from
# this package.
for ko in $(find lib/modules -path '*/hisilicon/*.ko' -o -path '*/goke/*.ko'); do
	[ -f "$new/$ko" ] || missing="$missing $ko"
done
echo "swapped $n modules"
[ -z "$missing" ] || echo "left as the image has them:$missing"
[ "$n" -ge 10 ] || { echo "FAIL: this build's modules do not match the image's" >&2; exit 1; }
