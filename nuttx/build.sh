#!/usr/bin/env bash
# Build NuttX for this chip: build/nuttx/nuttx.elf and nuttx.bin. `make nuttx` runs this; README.md says what it needs.
# Building the same commit twice with the same compiler gives the same bytes.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(dirname "$here")
out=$repo/build/nuttx
src=${NUTTX_SRC:-$repo/nuttx-src}               # nuttx.tar and apps.tar: README.md says how to make them
cross=${CROSS:-riscv64-unknown-elf-}
unset MAKEFLAGS MFLAGS MAKEOVERRIDES             # or make would pass its own settings on to NuttX's make

die() { echo "build.sh: $*" >&2; exit 1; }

# 1. Unpack NuttX and its programs, unchanged.
for tool in menuconfig olddefconfig; do
    command -v $tool > /dev/null || python3 -c "import $tool" 2> /dev/null \
        || die "NuttX needs Kconfiglib: sudo apt install python3-kconfiglib"
done
(cd "$src" && sha256sum --check --quiet "$here/port/sources.sha256") \
    || die "$src does not have the right nuttx.tar and apps.tar: see nuttx/README.md"
rm -rf "$out"
mkdir -p "$out/tree" "$out/bin"
tree=$out/tree
tar -xf "$src/nuttx.tar" -C "$tree"
tar -xf "$src/apps.tar" -C "$tree"

# 2. Put this chip, board and programs beside them, where NuttX looks for such additions.
cp -r "$here/port/chip" "$tree/mcore-chip"
cp -r "$here/port/board" "$tree/mcore-board"
cp -r "$here/apps" "$tree/apps/external"
python3 -B "$here/apps/mnist/tools/make_data.py" "$repo/fw/generated/mnist_data.h" "$tree/apps/external/mnist/mnist_data.h"

# 3. NuttX's configuration tools. Ubuntu's python3-kconfiglib has them, but not as commands.
for tool in menuconfig olddefconfig; do
    if ! command -v $tool > /dev/null; then
        printf '#!/bin/sh\nexec python3 -m %s "$@"\n' $tool > "$out/bin/$tool"
        chmod +x "$out/bin/$tool"
    fi
done
PATH=$out/bin:$PATH

# 4. Configure, as NuttX's tools/configure.sh would.
cp "$tree/mcore-board/configs/nsh/defconfig" "$tree/nuttx/.config"
cp "$tree/mcore-board/scripts/Make.defs" "$tree/nuttx/Make.defs"
cp "$here/port/version" "$tree/nuttx/.version"
echo 'CONFIG_BASE_DEFCONFIG="arty-a7:nsh"' >> "$tree/nuttx/.config"
make -C "$tree/nuttx" CROSSDEV="$cross" olddefconfig > "$out/configure.log" 2>&1 || die "configuring failed, see $out/configure.log"
while IFS= read -r line; do                      # it silently drops a setting if something it needs is off
    grep -qxF "$line" "$tree/nuttx/.config" || die "NuttX did not accept the setting $line"
done < <(grep '^CONFIG_' "$here/port/board/configs/nsh/defconfig")
grep -v CONFIG_BASE_DEFCONFIG "$tree/nuttx/.config" > "$tree/nuttx/.config.orig"

# 5. Build. Not with -j: then NuttX links its programs in whatever order they finish, and the bytes change. The date
#    that `uname -a` shows is that of the last commit to this folder, for the same reason.
SOURCE_DATE_EPOCH=$(git -C "$here" log -1 --format=%ct -- . 2> /dev/null || true)
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-0}
make -C "$tree/nuttx" CROSSDEV="$cross" > "$out/build.log" 2>&1 || die "the build failed, see $out/build.log"

cp "$tree/nuttx/nuttx" "$out/nuttx.elf"
cp "$tree/nuttx/nuttx.bin" "$out/nuttx.bin"
