// SPDX-License-Identifier: AGPL-3.0-or-later

package tunnel

import (
	"encoding/binary"
	"net"
	"os"
	"strings"
	"testing"
	"time"
)

// fakeRouter answers PCP / NAT-PMP questions on 127.0.0.1 the way a router would.
// mode: "pcp" (a PCP router), "natpmp" (NAT-PMP only), "otherport" (PCP, another port).
func fakeRouter(t *testing.T, mode string) func() {
	c, err := net.ListenUDP("udp4", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	old := natPort
	natPort = c.LocalAddr().(*net.UDPAddr).Port
	go func() {
		buf := make([]byte, 1100)
		for {
			n, from, err := c.ReadFromUDP(buf)
			if err != nil {
				return
			}
			q := buf[:n]
			var a []byte
			switch {
			case q[0] == 2 && mode == "natpmp": // PCP to a NAT-PMP router: unsupported version
				a = []byte{0, 0x80 | q[1], 0, 1, 0, 0, 0, 0}
			case q[0] == 2 && n >= 60:
				a = make([]byte, 60)
				a[0], a[1] = 2, 0x80|q[1]
				copy(a[4:8], q[4:8])
				copy(a[24:44], q[24:44]) // nonce, protocol, internal port, suggested port
				if mode == "otherport" {
					binary.BigEndian.PutUint16(a[42:], 40000)
				}
				copy(a[44:60], net.IPv4(203, 0, 113, 7).To16())
			case q[0] == 0 && q[1] == 0:
				a = []byte{0, 128, 0, 0, 0, 0, 0, 1, 198, 51, 100, 9}
			case q[0] == 0 && q[1] == 1 && n >= 12:
				a = make([]byte, 16)
				a[1] = 129
				copy(a[8:10], q[4:6])
				copy(a[10:12], q[6:8])
				copy(a[12:16], q[8:12])
			}
			if a != nil {
				c.WriteToUDP(a, from)
			}
		}
	}()
	return func() { c.Close(); natPort = old }
}

var lo = []net.IP{net.IPv4(127, 0, 0, 1)}

func TestPCPMap(t *testing.T) {
	defer fakeRouter(t, "pcp")()
	r := mapPortNAT(lo, 51820, time.Hour)
	if !r.Mapped || r.Method != "PCP" || r.ExternalIP != "203.0.113.7" || r.Error != "" {
		t.Fatalf("got %+v", r)
	}
}

func TestNATPMPFallback(t *testing.T) {
	defer fakeRouter(t, "natpmp")()
	r := mapPortNAT(lo, 51820, time.Hour)
	if !r.Mapped || r.Method != "NAT-PMP" || r.ExternalIP != "198.51.100.9" {
		t.Fatalf("got %+v", r)
	}
}

func TestPCPOtherPortIsAnError(t *testing.T) {
	defer fakeRouter(t, "otherport")()
	r := mapPortNAT(lo, 51820, time.Hour)
	if r.Mapped || !strings.Contains(r.Error, "40000") {
		t.Fatalf("got %+v", r)
	}
}

func TestNoRouterAnswers(t *testing.T) {
	c, _ := net.ListenUDP("udp4", &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1)}) // listens, never answers
	defer c.Close()
	old, oldTries := natPort, natTries
	natPort, natTries = c.LocalAddr().(*net.UDPAddr).Port, 1
	defer func() { natPort, natTries = old, oldTries }()
	r := mapPortNAT(lo, 51820, time.Hour)
	if r.Mapped || !strings.Contains(r.Error, "no PCP or NAT-PMP router answered") {
		t.Fatalf("got %+v", r)
	}
}

func TestPublicIPv6(t *testing.T) {
	for ip, want := range map[string]string{
		"2001:db8::1":    "2001:db8::1",
		"2a02:1:2::3":    "2a02:1:2::3",
		"fd12:3456::1":   "", // home-only (ULA)
		"fe80::1":        "", // link-local
		"::1":            "",
		"::ffff:1.2.3.4": "",
		"192.168.1.10":   "",
	} {
		if got := publicIPv6(net.ParseIP(ip)); got != want {
			t.Errorf("%s: got %q, want %q", ip, got, want)
		}
	}
}

// Asks the real home router for its public address in NAT-PMP and PCP (nothing is forwarded).
// Opt-in: PVSC_UPNP_LIVE=1 go test -run NATLive ./tunnel/
func TestNATLive(t *testing.T) {
	if testing.Short() || os.Getenv("PVSC_UPNP_LIVE") == "" {
		t.Skip("set PVSC_UPNP_LIVE=1 to ask the home router")
	}
	for _, gw := range routerGuesses() {
		a, _, err := natExchange(gw, []byte{0, natpmpOpAddr}, 12)
		t.Logf("NAT-PMP at %s: % x, %v", gw, a, err)
	}
	t.Logf("public IPv6 addresses: %v", GlobalIPv6())
}
