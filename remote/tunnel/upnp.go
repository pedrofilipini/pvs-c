// SPDX-License-Identifier: AGPL-3.0-or-later

package tunnel

import (
	"bytes"
	"encoding/xml"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"regexp"
	"strings"
	"time"
)

// UPnP-IGD, just enough to open WireGuard's UDP port on the home router and learn the
// home's public IPv4 address: the router answers on the home network only, nothing outside
// is asked. Routers without UPnP (or with it switched off) need a manual port forward.

type igd struct {
	control string // control URL of the WANIPConnection / WANPPPConnection service
	service string // its service type
	localIP string // this computer's address towards the router
	v6ctl   string // control URL of WANIPv6FirewallControl (IPv6 pinholes), "" if none
	v6svc   string
}

var locationRe = regexp.MustCompile(`(?i)\r\nlocation:\s*(\S+)`)

// discoverIGD finds the router's internet-gateway service with an SSDP search.
func discoverIGD(timeout time.Duration) (*igd, error) {
	c, err := net.ListenUDP("udp4", &net.UDPAddr{})
	if err != nil {
		return nil, err
	}
	defer c.Close()
	// Asked twice: to the whole network (the usual SSDP search) and straight to the likely
	// router addresses. A firewall such as Windows' on a network it treats as "Public" drops
	// the router's answer to the network-wide search (it comes from an address the question
	// wasn't sent to), but lets through the answer to a question sent to the router itself.
	targets := []*net.UDPAddr{{IP: net.IPv4(239, 255, 255, 250), Port: 1900}}
	for _, ip := range routerGuesses() {
		targets = append(targets, &net.UDPAddr{IP: ip, Port: 1900})
	}
	for _, st := range []string{
		"urn:schemas-upnp-org:device:InternetGatewayDevice:1",
		"urn:schemas-upnp-org:device:InternetGatewayDevice:2",
		"urn:schemas-upnp-org:service:WANIPConnection:1",
	} {
		for _, t := range targets {
			msg := "M-SEARCH * HTTP/1.1\r\nHOST: " + t.String() + "\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: " + st + "\r\n\r\n"
			c.WriteToUDP([]byte(msg), t)
		}
	}
	c.SetReadDeadline(time.Now().Add(timeout))
	seen := map[string]bool{}
	buf := make([]byte, 4096)
	var lastErr error = errors.New("no UPnP router answered on the home network")
	for {
		n, _, err := c.ReadFromUDP(buf)
		if err != nil {
			return nil, lastErr
		}
		m := locationRe.FindSubmatch(buf[:n])
		if m == nil || seen[string(m[1])] {
			continue
		}
		seen[string(m[1])] = true
		g, err := readDescription(string(m[1]))
		if err != nil {
			lastErr = err
			continue
		}
		return g, nil
	}
}

// routerGuesses returns the first address of each home (private IPv4) network this computer
// is on, which is where home routers almost always sit (192.168.1.1, 192.168.0.1, 10.0.0.1).
// Addresses of this computer itself are left out (virtual adapters often take the first one).
func routerGuesses() []net.IP {
	addrs, err := net.InterfaceAddrs()
	if err != nil {
		return nil
	}
	own := map[string]bool{}
	var nets []*net.IPNet
	for _, a := range addrs {
		n, ok := a.(*net.IPNet)
		if !ok || n.IP.To4() == nil || !n.IP.IsPrivate() || n.IP.IsLoopback() {
			continue
		}
		own[n.IP.To4().String()] = true
		nets = append(nets, n)
	}
	var out []net.IP
	seen := map[string]bool{}
	for _, n := range nets {
		ip := n.IP.To4().Mask(n.Mask)
		if ip == nil {
			continue
		}
		g := net.IPv4(ip[0], ip[1], ip[2], ip[3]+1).To4()
		if s := g.String(); !own[s] && !seen[s] {
			seen[s] = true
			out = append(out, g)
		}
	}
	return out
}

type xmlService struct {
	ServiceType string `xml:"serviceType"`
	ControlURL  string `xml:"controlURL"`
}

type xmlDevice struct {
	Services []xmlService `xml:"serviceList>service"`
	Devices  []xmlDevice  `xml:"deviceList>device"`
}

func (d *xmlDevice) find(kinds ...string) *xmlService {
	for i := range d.Services {
		for _, k := range kinds {
			if strings.Contains(d.Services[i].ServiceType, k) {
				return &d.Services[i]
			}
		}
	}
	for i := range d.Devices {
		if s := d.Devices[i].find(kinds...); s != nil {
			return s
		}
	}
	return nil
}

func readDescription(location string) (*igd, error) {
	cl := http.Client{Timeout: 4 * time.Second}
	resp, err := cl.Get(location)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	var root struct {
		URLBase string    `xml:"URLBase"`
		Device  xmlDevice `xml:"device"`
	}
	if err := xml.NewDecoder(io.LimitReader(resp.Body, 1<<20)).Decode(&root); err != nil {
		return nil, err
	}
	s := root.Device.find(":WANIPConnection:", ":WANPPPConnection:")
	if s == nil {
		return nil, errors.New("the UPnP device found is not an internet router")
	}
	base, err := url.Parse(location)
	if err != nil {
		return nil, err
	}
	if root.URLBase != "" {
		if b, err := url.Parse(root.URLBase); err == nil {
			base = b
		}
	}
	ctl, err := base.Parse(s.ControlURL)
	if err != nil {
		return nil, err
	}
	// which of this computer's addresses the router sees
	d, err := net.Dial("udp4", ctl.Host)
	if err != nil {
		return nil, err
	}
	local := d.LocalAddr().(*net.UDPAddr).IP.String()
	d.Close()
	g := &igd{control: ctl.String(), service: s.ServiceType, localIP: local}
	if f := root.Device.find(":WANIPv6FirewallControl:"); f != nil {
		if u, err := base.Parse(f.ControlURL); err == nil {
			g.v6ctl, g.v6svc = u.String(), f.ServiceType
		}
	}
	return g, nil
}

var faultRe = regexp.MustCompile(`<errorCode>(\d+)</errorCode>\s*<errorDescription>([^<]*)`)

func (g *igd) call(action, args string) (string, error) {
	return soapCall(g.control, g.service, action, args)
}

func soapCall(control, service, action, args string) (string, error) {
	body := `<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" s:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body>` +
		`<u:` + action + ` xmlns:u="` + service + `">` + args + `</u:` + action + `></s:Body></s:Envelope>`
	req, _ := http.NewRequest("POST", control, bytes.NewBufferString(body))
	req.Header.Set("Content-Type", `text/xml; charset="utf-8"`)
	req.Header.Set("SOAPAction", `"`+service+`#`+action+`"`)
	cl := http.Client{Timeout: 5 * time.Second}
	resp, err := cl.Do(req)
	if err != nil {
		return "", err
	}
	defer resp.Body.Close()
	b, _ := io.ReadAll(io.LimitReader(resp.Body, 1<<16))
	if resp.StatusCode != 200 {
		if m := faultRe.FindSubmatch(b); m != nil {
			return "", fmt.Errorf("router refused %s: %s %s", action, m[1], m[2])
		}
		return "", fmt.Errorf("router refused %s: HTTP %d", action, resp.StatusCode)
	}
	return string(b), nil
}

var extIPRe = regexp.MustCompile(`<NewExternalIPAddress>([^<]*)<`)

// UPnPResult is the outcome of one MapPort.
type UPnPResult struct {
	ExternalIP string `json:"external_ip,omitempty"`
	Mapped     bool   `json:"mapped"`
	Method     string `json:"method,omitempty"` // UPnP, PCP or NAT-PMP: what forwarded the port
	LocalIP    string `json:"local_ip,omitempty"`
	Error      string `json:"error,omitempty"`
	At         int64  `json:"at"`
}

// MapPort asks the router to forward UDP port to this computer for lease (renew before it
// ends) and returns the router's public address.
func MapPort(port int, desc string, lease time.Duration) UPnPResult {
	r := UPnPResult{At: time.Now().Unix()}
	g, err := discoverIGD(3 * time.Second)
	if err != nil {
		r.Error = err.Error()
		return r
	}
	r.LocalIP = g.localIP
	args := func(secs int) string {
		return fmt.Sprintf("<NewRemoteHost></NewRemoteHost><NewExternalPort>%d</NewExternalPort><NewProtocol>UDP</NewProtocol>"+
			"<NewInternalPort>%d</NewInternalPort><NewInternalClient>%s</NewInternalClient><NewEnabled>1</NewEnabled>"+
			"<NewPortMappingDescription>%s</NewPortMappingDescription><NewLeaseDuration>%d</NewLeaseDuration>",
			port, port, g.localIP, desc, secs)
	}
	_, err = g.call("AddPortMapping", args(int(lease.Seconds())))
	if err != nil && strings.Contains(err.Error(), " 725 ") { // OnlyPermanentLeasesSupported
		_, err = g.call("AddPortMapping", args(0))
	}
	if err != nil {
		r.Error = err.Error()
	} else {
		r.Mapped = true
		r.Method = "UPnP"
	}
	if out, err2 := g.call("GetExternalIPAddress", ""); err2 == nil {
		if m := extIPRe.FindStringSubmatch(out); m != nil {
			r.ExternalIP = strings.TrimSpace(m[1])
		}
	} else if r.Error == "" {
		r.Error = err2.Error()
	}
	return r
}
