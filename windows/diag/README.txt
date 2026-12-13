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
6. The file pvs-diag-<date>-<time>.txt appeared next to pvs-diag.exe. Its last section,
   "Diagnosis", says in plain words what works (OK), what is worth knowing (NOTE) and what
   stops pvsapp from working (PROBLEM), with what to do. docs/TROUBLESHOOTING.md in the
   pvs-c repository explains every line. Send the file if you asked someone for help.

The file has no password and no login cookie in it. It does include the serial numbers
of the PVS, its meters and the panels' microinverters, the PVS's Wi-Fi name, your
computer's local network addresses and Windows' name for its network, the names of pvsapp
collectors on the network, and pvsapp's PVS address and dashboard settings (never its
password). Your user folder appears as %USERPROFILE%.

Run it on the computer that runs pvsapp, with pvsapp running: the last step checks pvsapp's
settings and whether the phone app can find it.
