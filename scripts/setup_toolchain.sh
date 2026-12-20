#!/bin/bash
# Installs everything ColdChromeBox360 needs on Debian/Ubuntu (or WSL): build packages, the
# xenosworks/xsdk checkout, its GCC 15.3 / binutils 2.47 / newlib 4.6 cross toolchain for
# powerpc-xsdk-elf, glslang for the UI shaders, and libxsdk.a.
#
#   scripts/setup_toolchain.sh            # XSDK=~/xsdk, PREFIX=~/xsdk-gcc
#   XSDK=/opt/xsdk PREFIX=/opt/xsdk-gcc scripts/setup_toolchain.sh
#
# The toolchain build downloads ~136 MB from ftp.gnu.org and sourceware.org and takes 15-60 min.
set -euo pipefail
XSDK="${XSDK:-$HOME/xsdk}"
PREFIX="${PREFIX:-$HOME/xsdk-gcc}"
JOBS="${JOBS:-$(nproc)}"

SUDO=""
[ "$(id -u)" -eq 0 ] || SUDO=sudo
$SUDO apt-get update
$SUDO apt-get install -y build-essential bison flex texinfo libgmp-dev libmpfr-dev libmpc-dev curl xz-utils \
	patch python3 cmake ninja-build git glslang-tools

if [ ! -d "$XSDK/.git" ]; then
	git clone --depth 1 https://github.com/xenosworks/xsdk "$XSDK"
fi
if [ ! -x "$PREFIX/bin/powerpc-xsdk-elf-gcc" ]; then
	PREFIX="$PREFIX" WORK="${WORK:-$HOME/xsdk-gcc-work}" JOBS="$JOBS" bash "$XSDK/tools/toolchain/build.sh"
fi
make -C "$XSDK" -j"$JOBS" TOOLCHAIN="$PREFIX/bin/powerpc-xsdk-elf-"
echo
echo "Done. Build the title with:  make XSDK=$XSDK XSDK_TOOLCHAIN=$PREFIX"
