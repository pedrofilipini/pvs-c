pvs-diag - PVS connection test
==============================

This checks every way pvsapp can talk to your PVS and saves what it sees in a text file.
It only reads from the PVS. It changes nothing and installs nothing.

1. Unzip this folder anywhere (for example your Desktop).
2. Double-click pvs-diag.exe.
   Windows may say "Windows protected your PC": click "More info", then "Run anyway".
   (The program is not signed. Its source is windows/diag/pvs_diag.c in the pvs-c repository.)
3. Type the PVS address (the one pvsapp uses, for example 192.168.1.50) and press Enter.
4. For the password, just press Enter (it uses the usual one, the last 5 characters of
   the PVS serial number), unless you changed it.
5. Wait about 2 minutes, until it says "Press Enter to close".
6. Send back the file pvs-diag-<date>-<time>.txt that appeared next to pvs-diag.exe.

The file has no password and no login cookie in it. It does include the serial numbers
of the PVS and the panels' microinverters, and your computer's local network addresses.

It works best when pvsapp is stopped (right-click its tray icon > Exit) but is fine either way.
