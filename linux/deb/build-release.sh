#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Builds this computer's architecture's release package (pvsapp_VERSION_amd64.deb on a PC,
# pvsapp_VERSION_arm64.deb on a 64-bit Raspberry Pi) inside Ubuntu 22.04 (glibc 2.35), so it
# installs on Debian 12 and later, Ubuntu 22.04 and later, and Raspberry Pi OS 12 (bookworm)
# and later. A package built on a newer system would need that system's newer libraries.
#
#   bash linux/deb/build-release.sh [work folder]
#
# On Windows, in WSL (Ubuntu, Debian), as root so that no compiler is needed:
#   wsl -u root bash linux/deb/build-release.sh /root/pvsapp-release-build
#
# Needs no root:Ubuntu's minimal file system (ubuntu-base, checked against Ubuntu's
# checksums) runs in a user namespace (unshare). Go comes from go.dev, also checked. Leaves
# the package in linux/build/release. The work folder (default ~/pvsapp-release-build, about
# 1 GB) is kept for the next build; delete it when done.
set -euo pipefail
UBUNTU=22.04.5
GO_VERSION=1.27.4

SRC=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${1:-$HOME/pvsapp-release-build}
arch=$(dpkg --print-architecture)
ROOT=$WORK/ubuntu-$UBUNTU-$arch
mkdir -p "$WORK" "$SRC/linux/build/release"

if [ ! -x "$ROOT/bin/bash" ]; then
    base=ubuntu-base-$UBUNTU-base-$arch.tar.gz
    curl -fsSL "https://cdimage.ubuntu.com/ubuntu-base/releases/22.04/release/$base" -o "$WORK/$base"
    sum=$(curl -fsSL https://cdimage.ubuntu.com/ubuntu-base/releases/22.04/release/SHA256SUMS | grep " \*$base\$" | cut -d' ' -f1)
    echo "$sum  $WORK/$base" | sha256sum -c --quiet
    mkdir -p "$ROOT"
    tar -C "$ROOT" --no-same-owner -xzf "$WORK/$base" --exclude='./dev/*'
fi

# a copy of the source, without the parts the package doesn't use, with Unix line endings
rm -rf "$ROOT/src"
mkdir -p "$ROOT/src"
tar -C "$SRC" --exclude=./.git --exclude=./android --exclude=./windows --exclude=./macos \
    --exclude='*/build' -cf - . | tar -C "$ROOT/src" -xf -
grep -rIl $'\r' "$ROOT/src" | xargs -r sed -i 's/\r$//'
cp /etc/resolv.conf "$ROOT/etc/resolv.conf"

# Run by a user, only root is mapped in the user namespace, so dpkg can't give files to other
# users (root owns them all, which is fine for a build): its chown calls succeed without doing
# anything. Run by root (WSL's "wsl -u root", say), none of that is needed.
PRELOAD=
if [ "$(id -u)" != 0 ]; then
    echo 'int chown(){return 0;} int lchown(){return 0;} int fchown(){return 0;} int fchownat(){return 0;}' > "$WORK/nochown.c"
    cc -shared -fPIC -nostdlib -o "$ROOT/nochown.so" "$WORK/nochown.c"
    PRELOAD=/nochown.so
fi

cat > "$ROOT/build.sh" <<INNER
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8 PATH=/usr/local/go/bin:/usr/sbin:/usr/bin:/sbin:/bin
apt() { LD_PRELOAD=$PRELOAD apt-get -qq -o APT::Sandbox::User=root "\$@"; }
if [ ! -x /usr/local/go/bin/go ]; then
    apt update
    apt install -y --no-install-recommends build-essential libcurl4-openssl-dev libsqlite3-dev \
        dpkg-dev curl ca-certificates >/dev/null
    file=go$GO_VERSION.linux-$arch.tar.gz
    curl -fsSL "https://go.dev/dl/\$file" -o /tmp/go.tgz
    sum=\$(curl -fsSL "https://go.dev/dl/?mode=json&include=all" | tr -d ' \n' \
          | grep -o "\"filename\":\"\$file\"[^}]*" | sed 's/.*"sha256":"\([0-9a-f]*\)".*/\1/')
    echo "\$sum  /tmp/go.tgz" | sha256sum -c --quiet
    tar -C /usr/local -xzf /tmp/go.tgz
fi
cd /src/linux
make -s
make -s test
make -s deb
INNER

# root in a user namespace (or root itself): /dev and /proc from this computer, then the
# build in Ubuntu 22.04; the mounts end with the namespace
[ "$(id -u)" = 0 ] && userns= || userns=-r
unshare $userns -m -p -f sh -c '
    mkdir -p "$1/dev" "$1/proc"
    mount --rbind /dev "$1/dev"
    mount -t proc proc "$1/proc"
    HOME=/root PATH=/usr/sbin:/usr/bin:/sbin:/bin chroot "$1" /bin/bash /build.sh' sh "$ROOT"
cp "$ROOT"/src/linux/build/pvsapp_*_"$arch".deb "$SRC/linux/build/release/"
ls -l "$SRC/linux/build/release"
