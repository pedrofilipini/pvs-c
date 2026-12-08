#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Packs what "make" built into a Debian package, for Debian, Ubuntu, Raspberry Pi OS and the
# like:  make deb  (or: sh deb/make-deb.sh VERSION, from linux/ after make)
#
#   build/pvsapp_VERSION_ARCH.deb    install: sudo apt install ./pvsapp_VERSION_ARCH.deb
#
# Same files and places as "sudo make install": the program in /opt/pvsapp, the database in
# /var/lib/pvsapp, the service run by the system user pvsapp. Needs dpkg-deb, and
# dpkg-shlibdeps (package dpkg-dev) to work out which libraries it depends on.
# The release packages are built on an older system so they install on more: deb/build-release.sh.
set -eu
cd "$(dirname "$0")/.."
VERSION=${1:?usage: make-deb.sh VERSION}
ARCH=$(dpkg --print-architecture)
B=build
P=$B/deb-root
rm -rf "$P"
mkdir -p "$P/DEBIAN" "$P/opt/pvsapp/web" "$P/lib/systemd/system" "$P/usr/share/doc/pvsapp"

install -m 755 $B/pvsapp $B/pvs-cli "$P/opt/pvsapp/"
install -m 644 $B/web/* "$P/opt/pvsapp/web/"
install -m 644 pvsapp.ini.example README.md "$P/opt/pvsapp/"
install -m 644 pvsapp.service "$P/lib/systemd/system/pvsapp.service"
install -m 644 ../LICENSE "$P/usr/share/doc/pvsapp/copyright"
# folders 755 whatever the umask was
find "$P" -type d -exec chmod 755 {} +
for s in postinst prerm postrm; do install -m 755 deb/$s "$P/DEBIAN/$s"; done

# the libraries pvsapp and pvs-cli link to, as package names and versions (libc6, libcurl4, ...)
mkdir -p $B/shlibdeps/debian
printf 'Source: pvsapp\n\nPackage: pvsapp\nArchitecture: any\n' > $B/shlibdeps/debian/control
DEPENDS=$(cd $B/shlibdeps && dpkg-shlibdeps -O "../../$P/opt/pvsapp/pvsapp" "../../$P/opt/pvsapp/pvs-cli" 2>/dev/null \
          | sed -n 's/^shlibs:Depends=//p')
[ -n "$DEPENDS" ] || { echo "make-deb.sh: dpkg-shlibdeps found no dependencies (is dpkg-dev installed?)" >&2; exit 1; }

cat > "$P/DEBIAN/control" <<CTRL
Package: pvsapp
Version: $VERSION
Architecture: $ARCH
Maintainer: pvs-c <https://github.com/pedrofilipini/pvs-c/issues>
Depends: $DEPENDS, passwd, systemd
Section: net
Priority: optional
Homepage: https://github.com/pedrofilipini/pvs-c
Installed-Size: $(du -sk "$P" | cut -f1)
Description: collector and web dashboard for SunPower/SunStrong PVS6 solar systems
 pvsapp reads production, home use, grid and per-panel data from the PVS on
 the local network, stores the history in SQLite and serves a web dashboard
 on port 8080. It finds the PVS by itself; settings are in
 /opt/pvsapp/pvsapp.ini. Phones pair with it for the Solar Android app.
CTRL

OUT=$B/pvsapp_${VERSION}_$ARCH.deb
dpkg-deb --root-owner-group -Zxz --build "$P" "$OUT"
echo "Built $OUT"
