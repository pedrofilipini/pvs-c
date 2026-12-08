#!/bin/sh
# Installs (or updates) the macOS download of pvsapp and starts it: the same as
# "sudo make install" plus starting the launchd service, for the prebuilt download.
#
#   sudo ./install.sh              install or update, and start (at every boot too)
#   sudo ./install.sh uninstall    stop and remove the program (keeps settings, database and log)
#
# Run it from the unpacked folder, from your own account: the service runs as you
# (or choose the user: sudo RUN_USER=name ./install.sh). See README.md.
set -eu

PREFIX=/usr/local/pvsapp
DATADIR=/usr/local/var/pvsapp
PLIST=/Library/LaunchDaemons/com.pvsapp.collector.plist
LABEL=system/com.pvsapp.collector
RUN_USER=${RUN_USER:-${SUDO_USER:-}}
cd "$(dirname "$0")"

if [ "$(id -u)" != 0 ]; then
    echo "Run it with sudo:  sudo ./install.sh"; exit 1
fi

if [ "${1:-}" = uninstall ]; then
    launchctl bootout "$LABEL" 2>/dev/null || true
    rm -f "$PLIST"
    rm -rf "$PREFIX/web"
    rm -f "$PREFIX/pvsapp" "$PREFIX/pvs-cli" "$PREFIX/pvsapp.ini.example" "$PREFIX/README.md"
    echo "Removed. Kept: $PREFIX/pvsapp.ini (your settings) and $DATADIR (your database and log)."
    exit 0
fi

if [ -z "$RUN_USER" ] || [ "$RUN_USER" = root ]; then
    echo "Run it as: sudo ./install.sh   (from your own account; the service runs as you)"
    echo "or choose the user:  sudo RUN_USER=name ./install.sh"; exit 1
fi
for f in pvsapp pvs-cli web pvsapp.ini.example com.pvsapp.collector.plist; do
    [ -e "$f" ] || { echo "$f is missing: run install.sh from the unpacked download"; exit 1; }
done

# a browser download is marked as "from the internet"; macOS would then refuse to start the
# unsigned program from launchd. This folder is what you chose to install, so unmark it.
xattr -dr com.apple.quarantine . 2>/dev/null || true

# an update: stop the running copy first (it saves pending readings)
launchctl bootout "$LABEL" 2>/dev/null || true

install -d -m 755 "$PREFIX" "$PREFIX/web"
install -m 755 pvsapp pvs-cli "$PREFIX/"
install -m 644 web/* "$PREFIX/web/"
install -m 644 pvsapp.ini.example README.md "$PREFIX/"
[ -f "$PREFIX/pvsapp.ini" ] || install -m 600 -o "$RUN_USER" pvsapp.ini.example "$PREFIX/pvsapp.ini"
install -d -m 755 -o "$RUN_USER" "$DATADIR"
touch "$DATADIR/pvsapp.log"
chown "$RUN_USER" "$DATADIR/pvsapp.log"
sed "s|__USER__|$RUN_USER|" com.pvsapp.collector.plist > "$PLIST"
chown root:wheel "$PLIST"
chmod 644 "$PLIST"

launchctl enable "$LABEL" 2>/dev/null || true
launchctl bootstrap system "$PLIST"

echo
echo "pvsapp $("$PREFIX/pvsapp" --version | sed 's/^pvsapp //') is running as $RUN_USER, and starts at every boot."
echo "  Dashboard:  http://localhost:8080/   (from other devices: http://$(scutil --get LocalHostName 2>/dev/null || hostname).local:8080/)"
echo "  Log:        tail -f $DATADIR/pvsapp.log"
echo "  Settings:   $PREFIX/pvsapp.ini (optional: with host empty, pvsapp finds the PVS itself);"
echo "              after a change: sudo launchctl kickstart -k $LABEL"
