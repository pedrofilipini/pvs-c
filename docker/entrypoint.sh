#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Starts pvsapp with /data/pvsapp.ini, made from the example the first time: settings,
# database and the Away from home key stay in the /data volume across updates of the image.
set -e
INI=/data/pvsapp.ini
if [ ! -f "$INI" ]; then
    {
        echo "# pvsapp configuration - Docker version (docker/README.md)"
        echo "# Made at the first start; edit it, then: docker restart pvsapp"
        echo "#"
        sed -e 's|^database = .*|database = /data/pvs_data.db|' /opt/pvsapp/pvsapp.ini.example
    } > "$INI"
    echo "Created $INI (the PVS is found on the local network: host is empty)"
fi
exec /opt/pvsapp/pvsapp "$INI"
