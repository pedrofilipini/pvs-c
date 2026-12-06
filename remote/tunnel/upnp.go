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
	control  string // control URL of the WANIPConnection / WANPPPConnection service
	service  string // its service type
	localIP  string // this computer's address towards the router
}

var locationRe = regexp.MustCompile(`(?i)\r\nlocation:\s*(\S+)`)

// discoverIGD finds the router's internet-gateway service with an SSDP search.
func discoverIGD(timeout time.Duration) (*igd, error) {
	c, err := net.ListenUDP("udp4", &net.UDPAddr{})
	if err != nil {
		return nil, err
	}
	defer c.Close()
	group := &net.UDPAddr{IP: net.IPv4(239, 255, 255, 250), Port: 1900}
	for _, st := range []string{
		"urn:schemas-upnp-org:device:InternetGatewayDevice:1",
		"urn:schemas-upnp-org:device:InternetGatewayDevice:2",
		"urn:schemas-upnp-org:service:WANIPConnection:1",
	} {
		msg := "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: " + st + "\r\n\r\n"
		c.WriteToUDP([]byte(msg), group)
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

type xmlService struct {
	ServiceType string `xml:"serviceType"`
	ControlURL  string `xml:"controlURL"`
}

type xmlDevice struct {
	Services []xmlService `xml:"serviceList>service"`
	Devices  []xmlDevice  `xml:"deviceList>device"`
}

func (d *xmlDevice) find() *xmlService {
	for i := range d.Services {
		t := d.Services[i].ServiceType
		if strings.Contains(t, ":WANIPConnection:") || strings.Contains(t, ":WANPPPConnection:") {
			return &d.Services[i]
		}
	}
	for i := range d.Devices {
		if s := d.Devices[i].find(); s != nil {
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
	s := root.Device.find()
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
	return &igd{control: ctl.String(), service: s.ServiceType, localIP: local}, nil
}

var faultRe = regexp.MustCompile(`<errorCode>(\d+)</errorCode>\s*<errorDescription>([^<]*)`)

func (g *igd) call(action, args string) (string, error) {
	body := `<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" s:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body>` +
		`<u:` + action + ` xmlns:u="` + g.service + `">` + args + `</u:` + action + `></s:Body></s:Envelope>`
	req, _ := http.NewRequest("POST", g.control, bytes.NewBufferString(body))
	req.Header.Set("Content-Type", `text/xml; charset="utf-8"`)
	req.Header.Set("SOAPAction", `"`+g.service+`#`+action+`"`)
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
