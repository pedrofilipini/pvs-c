/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* firewall.h - is Windows Firewall letting pvsapp in, and the one-click fix.
 *
 * Phones reach pvsapp from outside this computer: the dashboard (TCP http_port) on the home
 * network, and Away from home (WireGuard, UDP remote_port) from the internet. Windows
 * Firewall lets neither in without an "allow" rule for pvsapp.exe that covers the home
 * network's type, and on a network Windows treats as Public such a rule is rarely there.
 *
 * fw_check() reads the rules (no admin needed). fw_request_fix() starts pvsapp.exe again as
 * administrator (one Windows prompt) with --allow-firewall, which runs fw_fix_elevated():
 * mark the home network as Private if Windows has it as Public, switch off any rule that
 * blocks pvsapp, and add one rule allowing pvsapp in on Private and domain networks only
 * (never Public: on a café's Wi-Fi a laptop's dashboard stays closed).
 */
#ifndef PVSAPP_FIREWALL_H
#define PVSAPP_FIREWALL_H

#include <windows.h>

typedef struct {
    int  checked;            /* 1 = the check ran */
    int  profile;            /* home network's type: 1 domain, 2 private, 4 public, 0 unknown */
    char network[128];       /* its name, UTF-8 ("" if unknown) */
    int  firewall_on;        /* Windows Firewall is on for that type */
    int  allow_tcp, allow_udp; /* an enabled allow rule for pvsapp.exe covers it (TCP / UDP) */
    int  blocked;            /* an enabled block rule for pvsapp.exe covers it */
    int  ok;                 /* nothing to fix: firewall off, or allowed and not blocked */
    char error[160];         /* why the check could not run */
} fw_status;

/* Check the firewall for this pvsapp.exe. Any thread; returns 0 if the check ran. */
int fw_check(fw_status *s);
/* The same for another program's rules (full path; NULL = this exe): pvs-diag checks pvsapp.exe. */
int fw_check_exe(const wchar_t *exe, fw_status *s);

/* Ask Windows to run the fix as administrator and wait for it (may take as long as the user
 * takes to answer the prompt). Returns 0 = done, 1 = the user said No, -1 = failed (msg says
 * why). owner may be NULL. */
int fw_request_fix(HWND owner, char *msg, size_t n);

/* The fix itself, run by "pvsapp.exe --allow-firewall" as administrator: returns the process
 * exit code (0 = done; 2 = could not make the network Private; 3 = could not add the rule;
 * 4 = Windows' firewall interfaces unavailable). */
int fw_fix_elevated(void);

/* Text for fw_fix_elevated's exit code. */
const char *fw_fix_message(int code);

/* JSON object for the dashboard ("firewall": ...), from fw_check. */
void fw_status_json(const fw_status *s, char *out, size_t n);

#endif
