// SPDX-License-Identifier: AGPL-3.0-or-later

// Package main is the remote-access core as a C library for pvsapp:
//
//	go build -buildmode=c-archive -o <build>/libpvsremote.a ./capi
//
// which also writes libpvsremote.h. pvsapp's shared code (src/pvsapp_remote.inc) calls these
// functions; strings go in as C strings and come back in caller-supplied buffers.
package main

/*
#include <stdlib.h>
*/
import "C"

import (
	"encoding/json"
	"net/netip"
	"strings"
	"sync"
	"time"
	"unsafe"

	"pvsc/remote/tunnel"
)

var (
	mu       sync.Mutex
	srv      *tunnel.Server
	upnp     tunnel.UPnPResult
	pinholes tunnel.PinholeResult
	upnpOn   bool
	stopUPnP chan struct{}
)

// put copies s into the C buffer out of size n, always NUL-terminated; returns 0, or -1 if cut.
func put(out *C.char, n C.int, s string) C.int {
	if out == nil || n <= 0 {
		return -1
	}
	b := unsafe.Slice((*byte)(unsafe.Pointer(out)), int(n))
	k := copy(b[:n-1], s)
	b[k] = 0
	if k < len(s) {
		return -1
	}
	return 0
}

//export pvs_remote_genkey
func pvs_remote_genkey(priv *C.char, pub *C.char, n C.int) C.int {
	p, q, err := tunnel.GenerateKey()
	if err != nil {
		return -1
	}
	if put(priv, n, p) != 0 || put(pub, n, q) != 0 {
		return -1
	}
	return 0
}

//export pvs_remote_pubkey
func pvs_remote_pubkey(priv *C.char, pub *C.char, n C.int) C.int {
	q, err := tunnel.PublicKey(C.GoString(priv))
	if err != nil {
		return -1
	}
	return put(pub, n, q)
}

//export pvs_remote_random
func pvs_remote_random(nbytes C.int, out *C.char, n C.int) C.int {
	s, err := tunnel.RandomCode(int(nbytes))
	if err != nil {
		return -1
	}
	return put(out, n, s)
}

//export pvs_remote_mac_ok
func pvs_remote_mac_ok(secret, msg, mac *C.char) C.int {
	if tunnel.MacOK(C.GoString(secret), C.GoString(msg), C.GoString(mac)) {
		return 1
	}
	return 0
}

// pvs_remote_pair_mac_ok checks a change sent by a paired phone (tunnel.PairMac): this
// server's private key, the phone's public key, the message and the phone's MAC. 1 = good.
//
//export pvs_remote_pair_mac_ok
func pvs_remote_pair_mac_ok(priv, phonePub, msg, mac *C.char) C.int {
	if tunnel.PairMacOK(C.GoString(priv), C.GoString(phonePub), C.GoString(msg), C.GoString(mac)) {
		return 1
	}
	return 0
}

// pvs_remote_start starts WireGuard on UDP port, serving target ("127.0.0.1:8080") inside the
// tunnel. With use_upnp it also keeps a port mapping on the router (renewed every 20
// minutes; UPnP, else PCP / NAT-PMP) and asks for an IPv6 firewall pinhole. Returns 0, or -1
// with the reason in err.
//
//export pvs_remote_start
func pvs_remote_start(priv *C.char, port C.int, target *C.char, useUPnP C.int, errOut *C.char, n C.int) C.int {
	mu.Lock()
	defer mu.Unlock()
	if srv != nil {
		return 0
	}
	s, err := tunnel.StartServer(C.GoString(priv), int(port), C.GoString(target))
	if err != nil {
		put(errOut, n, err.Error())
		return -1
	}
	srv = s
	if useUPnP != 0 {
		upnpOn = true
		stopUPnP = make(chan struct{})
		go upnpLoop(int(port), stopUPnP)
	}
	return 0
}

// mapPort tries UPnP, then PCP / NAT-PMP (routers without UPnP, Apple's among them).
func mapPort(port int) tunnel.UPnPResult {
	r := tunnel.MapPort(port, "pvsapp remote access", time.Hour)
	if r.Mapped {
		return r
	}
	n := tunnel.MapPortNAT(port, time.Hour)
	if n.Mapped {
		return n
	}
	if n.ExternalIP == "" {
		n.ExternalIP = r.ExternalIP
	}
	if n.LocalIP == "" {
		n.LocalIP = r.LocalIP
	}
	if n.Method == "" { // neither answered usefully: say why for both
		n.Error = "UPnP: " + r.Error + "; " + n.Error
	}
	return n
}

func upnpLoop(port int, stop chan struct{}) {
	for {
		r := mapPort(port)
		p := tunnel.OpenPinholes(port, time.Hour)
		mu.Lock()
		upnp, pinholes = r, p
		mu.Unlock()
		wait := 20 * time.Minute
		if r.Error != "" || p.Error != "" {
			wait = 5 * time.Minute
		}
		select {
		case <-stop:
			return
		case <-time.After(wait):
		}
	}
}

// pvs_remote_set_peers replaces the paired phones: one "public_key tunnel_ip" per line.
//
//export pvs_remote_set_peers
func pvs_remote_set_peers(peers *C.char) C.int {
	var list []tunnel.Peer
	for _, line := range strings.Split(C.GoString(peers), "\n") {
		f := strings.Fields(line)
		if len(f) == 2 {
			list = append(list, tunnel.Peer{PublicKey: f[0], IP: f[1]})
		}
	}
	mu.Lock()
	s := srv
	mu.Unlock()
	if s == nil {
		return -1
	}
	if s.SetPeers(list) != nil {
		return -1
	}
	return 0
}

// pvs_remote_status writes JSON: {"running", "peers": [...], "upnp": {...}, "errors": [...]}.
//
//export pvs_remote_status
func pvs_remote_status(out *C.char, n C.int) C.int {
	mu.Lock()
	s, u, p, on := srv, upnp, pinholes, upnpOn
	mu.Unlock()
	st := struct {
		Running bool                  `json:"running"`
		Peers   []tunnel.PeerStatus   `json:"peers"`
		UPnP    *tunnel.UPnPResult    `json:"upnp"`
		IPv6    *tunnel.PinholeResult `json:"ipv6"`
		Errors  []string              `json:"errors"`
	}{Running: s != nil, Peers: []tunnel.PeerStatus{}, Errors: []string{}}
	if on {
		st.UPnP = &u
		if p.At != 0 {
			st.IPv6 = &p
		}
	}
	if st.IPv6 == nil && s != nil { // router not asked: the addresses alone
		st.IPv6 = &tunnel.PinholeResult{Addresses: tunnel.GlobalIPv6()}
	}
	if st.IPv6 != nil && st.IPv6.Addresses == nil {
		st.IPv6.Addresses = []string{}
	}
	if s != nil {
		if p, err := s.Status(); err == nil && p != nil {
			st.Peers = p
		}
		if e := s.Errors(); e != nil {
			st.Errors = e
		}
	}
	b, _ := json.Marshal(st)
	return put(out, n, string(b))
}

// pvs_remote_external_ip writes the home's public address as the router reported it over
// UPnP ("" if unknown). Returns 1 when it is not a public address (double NAT or CGNAT:
// phones outside cannot reach this port), else 0.
//
//export pvs_remote_external_ip
func pvs_remote_external_ip(out *C.char, n C.int) C.int {
	mu.Lock()
	ip := upnp.ExternalIP
	mu.Unlock()
	put(out, n, ip)
	if a, err := netip.ParseAddr(ip); err == nil && (a.IsPrivate() || cgnat.Contains(a) || a.IsLoopback() || a.IsLinkLocalUnicast()) {
		return 1
	}
	return 0
}

var cgnat = netip.MustParsePrefix("100.64.0.0/10")

// pvs_remote_ipv6 writes this computer's public IPv6 addresses, separated by spaces ("" if
// none): phones on IPv6 reach it there with no port forward. Returns how many.
//
//export pvs_remote_ipv6
func pvs_remote_ipv6(out *C.char, n C.int) C.int {
	a := tunnel.GlobalIPv6()
	put(out, n, strings.Join(a, " "))
	return C.int(len(a))
}

//export pvs_remote_stop
func pvs_remote_stop() {
	mu.Lock()
	defer mu.Unlock()
	if stopUPnP != nil {
		close(stopUPnP)
		stopUPnP = nil
	}
	if srv != nil {
		srv.Close()
		srv = nil
	}
}

func main() {}
