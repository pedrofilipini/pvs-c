/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_mdns - lets phones find pvsapp on the home network without typing an address.
 *
 * Part of pvsapp, not of libpvs. A small multicast DNS (mDNS / DNS-SD, RFC 6762 and 6763)
 * responder: it answers questions for the service type _pvsapp._tcp on the local network,
 * the way printers and media players announce themselves. Nothing leaves the home network
 * and nothing outside it is involved. It shares UDP port 5353 with the operating system's
 * own responder (Avahi, mDNSResponder, Windows' DNS client). */
#ifndef PVSAPP_MDNS_H
#define PVSAPP_MDNS_H

/* Starts the responder on a background thread. bind is pvsapp's http_bind: nothing is
 * announced when it is a loopback address (the dashboard is then for this computer only);
 * a specific address is the only one announced. log receives one line per event (may be
 * NULL). Returns 0 when the thread started. */
int mdns_start(const char *bind, int port, void (*log)(int error, const char *msg));

/* This computer's IPv4 addresses on the local network (not loopback, not link-local, and
 * not 100.64.0.0/10, which VPNs such as Tailscale use), as dotted text; returns how many. */
int mdns_local_addresses(char out[][16], int max);

/* the name announced, such as "pvsapp on raspberrypi" (after mdns_start) */
const char *mdns_instance_name(void);

#endif
