// SPDX-License-Identifier: AGPL-3.0-or-later

package tunnel

import (
	"fmt"
	"net"
	"net/netip"
	"regexp"
	"sort"
	"sync"
	"time"
)

// Away from home over IPv6. With IPv6 there is no address sharing: this computer's own
// global address can be reached from outside, so there is nothing to forward, and it also
// works when the home's IPv4 address is shared with other customers (CGNAT). The router's
// IPv6 firewall may still drop what comes in; routers with UPnP's IPv6 firewall control
// are asked to let WireGuard's port through ("a pinhole").

var global6 = netip.MustParsePrefix("2000::/3")

// GlobalIPv6 lists this computer's public IPv6 addresses (2000::/3 on interfaces that are up;
// not fd00::/8 home-only addresses, not link-local ones), sorted.
func GlobalIPv6() []string {
	ifs, err := net.Interfaces()
	if err != nil {
		return nil
	}
	var out []string
	for _, i := range ifs {
		if i.Flags&net.FlagUp == 0 || i.Flags&net.FlagLoopback != 0 {
			continue
		}
		addrs, _ := i.Addrs()
		for _, a := range addrs {
			n, ok := a.(*net.IPNet)
			if !ok {
				continue
			}
			if s := publicIPv6(n.IP); s != "" {
				out = append(out, s)
			}
		}
	}
	sort.Strings(out)
	return out
}

func publicIPv6(ip net.IP) string {
	a, ok := netip.AddrFromSlice(ip)
	if !ok || a.Is4() || a.Is4In6() || !global6.Contains(a) {
		return ""
	}
	return a.String()
}

// PinholeResult is the outcome of one OpenPinholes.
type PinholeResult struct {
	Addresses []string `json:"addresses"`        // this computer's public IPv6 addresses
	Opened    []string `json:"opened,omitempty"` // those the router's firewall now lets in
	Error     string   `json:"error,omitempty"`
	At        int64    `json:"at"`
}

var (
	pinMu  sync.Mutex
	pinIDs = map[string]string{} // address -> the router's id for its pinhole
)

var pinIDRe = regexp.MustCompile(`<UniqueID>(\d+)<`)

// OpenPinholes asks the router (UPnP WANIPv6FirewallControl) to let UDP port in to each of
// this computer's public IPv6 addresses for lease; renews pinholes it opened before.
func OpenPinholes(port int, lease time.Duration) PinholeResult {
	r := PinholeResult{Addresses: GlobalIPv6(), At: time.Now().Unix()}
	if len(r.Addresses) == 0 {
		return r
	}
	g, err := discoverIGD(3 * time.Second)
	if err != nil {
		r.Error = "IPv6 firewall: " + err.Error()
		return r
	}
	if g.v6ctl == "" {
		r.Error = "the router offers no IPv6 firewall control over UPnP; if phones can't connect over IPv6, allow UDP port " +
			fmt.Sprint(port) + " to this computer in the router's IPv6 firewall"
		return r
	}
	secs := int(lease.Seconds())
	if secs > 86400 {
		secs = 86400
	}
	pinMu.Lock()
	defer pinMu.Unlock()
	for _, a := range r.Addresses {
		if id := pinIDs[a]; id != "" {
			if _, err := soapCall(g.v6ctl, g.v6svc, "UpdatePinhole",
				fmt.Sprintf("<UniqueID>%s</UniqueID><NewLeaseTime>%d</NewLeaseTime>", id, secs)); err == nil {
				r.Opened = append(r.Opened, a)
				continue
			}
		}
		out, err := soapCall(g.v6ctl, g.v6svc, "AddPinhole", fmt.Sprintf(
			"<RemoteHost></RemoteHost><RemotePort>0</RemotePort><InternalClient>%s</InternalClient>"+
				"<InternalPort>%d</InternalPort><Protocol>17</Protocol><LeaseTime>%d</LeaseTime>", a, port, secs))
		if err != nil {
			r.Error = "IPv6 firewall: " + err.Error()
			continue
		}
		if m := pinIDRe.FindStringSubmatch(out); m != nil {
			pinIDs[a] = m[1]
		}
		r.Opened = append(r.Opened, a)
	}
	return r
}
