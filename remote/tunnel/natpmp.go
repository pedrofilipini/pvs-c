// SPDX-License-Identifier: AGPL-3.0-or-later

package tunnel

import (
	"crypto/rand"
	"encoding/binary"
	"errors"
	"fmt"
	"net"
	"time"
)

// PCP (RFC 6887) and its older form NAT-PMP (RFC 6886): what routers without UPnP, Apple's
// among them, offer to open a port. One UDP question to the router on port 5351; nothing
// outside the home is asked. PCP is tried first; a router that only knows NAT-PMP answers
// it with "unsupported version", and is then asked in NAT-PMP.

// natPort is the router's PCP / NAT-PMP port (changed by the tests).
var natPort = 5351

// natTries: each question is sent up to this many times, waiting 250 ms, 500 ms, ...
var natTries = 3

const (
	pcpVersion     = 2
	pcpOpMap       = 1
	pcpResultOK    = 0
	pcpUnsuppVer   = 1
	natpmpOpAddr   = 0
	natpmpOpMapUDP = 1
)

var errUnsupportedVersion = errors.New("the router does not speak PCP")

// natExchange sends q to the router and returns the first answer of at least min bytes.
func natExchange(gw net.IP, q []byte, min int) ([]byte, net.IP, error) {
	c, err := net.DialUDP("udp4", nil, &net.UDPAddr{IP: gw, Port: natPort})
	if err != nil {
		return nil, nil, err
	}
	defer c.Close()
	local := c.LocalAddr().(*net.UDPAddr).IP
	buf := make([]byte, 1100)
	wait := 250 * time.Millisecond
	for i := 0; i < natTries; i++ {
		if _, err := c.Write(q); err != nil {
			return nil, local, err
		}
		c.SetReadDeadline(time.Now().Add(wait))
		for {
			n, err := c.Read(buf)
			if err != nil {
				break // timeout (or "port unreachable": nothing listens on the router)
			}
			if n >= min || (n >= 4 && buf[0] != q[0]) {
				return buf[:n], local, nil
			}
		}
		wait *= 2
	}
	return nil, local, fmt.Errorf("no answer from %s", gw)
}

// pcpMap asks for UDP port to be forwarded to this computer for lease; returns the public
// address and port the router gave.
func pcpMap(gw net.IP, port int, lease time.Duration) (net.IP, int, error) {
	// the client address goes in the request: learn it from the route to the router
	c, err := net.DialUDP("udp4", nil, &net.UDPAddr{IP: gw, Port: natPort})
	if err != nil {
		return nil, 0, err
	}
	local := c.LocalAddr().(*net.UDPAddr).IP.To4()
	c.Close()
	q := make([]byte, 60)
	q[0], q[1] = pcpVersion, pcpOpMap
	binary.BigEndian.PutUint32(q[4:], uint32(lease.Seconds()))
	copy(q[8:24], net.IPv4(local[0], local[1], local[2], local[3]).To16()) // ::ffff:a.b.c.d
	nonce := q[24:36]
	rand.Read(nonce)
	q[36] = 17 // UDP
	binary.BigEndian.PutUint16(q[40:], uint16(port))
	binary.BigEndian.PutUint16(q[42:], uint16(port)) // ask for the same port outside
	copy(q[44:60], net.IPv4zero.To16())              // any public address
	a, _, err := natExchange(gw, q, 60)
	if err != nil {
		return nil, 0, err
	}
	if a[0] != pcpVersion {
		return nil, 0, errUnsupportedVersion // a NAT-PMP-only router (version 0 answer)
	}
	if len(a) < 60 || a[1] != 0x80|pcpOpMap {
		return nil, 0, errors.New("the router's PCP answer could not be read")
	}
	if a[3] == pcpUnsuppVer {
		return nil, 0, errUnsupportedVersion
	}
	if a[3] != pcpResultOK {
		return nil, 0, fmt.Errorf("the router refused (PCP result %d)", a[3])
	}
	if string(a[24:36]) != string(nonce) {
		return nil, 0, errors.New("the router's PCP answer was for another question")
	}
	ext := net.IP(append([]byte(nil), a[44:60]...))
	if v4 := ext.To4(); v4 != nil {
		ext = v4
	}
	return ext, int(binary.BigEndian.Uint16(a[42:])), nil
}

// natpmpMap does the same in NAT-PMP: the public address, then the mapping.
func natpmpMap(gw net.IP, port int, lease time.Duration) (net.IP, int, error) {
	a, _, err := natExchange(gw, []byte{0, natpmpOpAddr}, 12)
	if err != nil {
		return nil, 0, err
	}
	if len(a) < 12 || a[0] != 0 || a[1] != 128+natpmpOpAddr {
		return nil, 0, errors.New("the router's NAT-PMP answer could not be read")
	}
	if r := binary.BigEndian.Uint16(a[2:]); r != 0 {
		return nil, 0, fmt.Errorf("the router refused (NAT-PMP result %d)", r)
	}
	ext := net.IPv4(a[8], a[9], a[10], a[11]).To4()
	q := make([]byte, 12)
	q[1] = natpmpOpMapUDP
	binary.BigEndian.PutUint16(q[4:], uint16(port))
	binary.BigEndian.PutUint16(q[6:], uint16(port))
	binary.BigEndian.PutUint32(q[8:], uint32(lease.Seconds()))
	a, _, err = natExchange(gw, q, 16)
	if err != nil {
		return nil, 0, err
	}
	if len(a) < 16 || a[0] != 0 || a[1] != 128+natpmpOpMapUDP {
		return nil, 0, errors.New("the router's NAT-PMP answer could not be read")
	}
	if r := binary.BigEndian.Uint16(a[2:]); r != 0 {
		return nil, 0, fmt.Errorf("the router refused (NAT-PMP result %d)", r)
	}
	return ext, int(binary.BigEndian.Uint16(a[10:])), nil
}

// MapPortNAT forwards UDP port with PCP, or NAT-PMP, on the first router that answers.
func MapPortNAT(port int, lease time.Duration) UPnPResult {
	return mapPortNAT(routerGuesses(), port, lease)
}

func mapPortNAT(gws []net.IP, port int, lease time.Duration) UPnPResult {
	r := UPnPResult{At: time.Now().Unix()}
	if len(gws) == 0 {
		r.Error = "no home network found"
		return r
	}
	var lastErr error
	for _, gw := range gws {
		ext, got, err := pcpMap(gw, port, lease)
		method := "PCP"
		if errors.Is(err, errUnsupportedVersion) {
			ext, got, err = natpmpMap(gw, port, lease)
			method = "NAT-PMP"
		}
		if err != nil {
			lastErr = err
			continue
		}
		r.Method = method
		if d, err := net.Dial("udp4", net.JoinHostPort(gw.String(), "1")); err == nil {
			r.LocalIP = d.LocalAddr().(*net.UDPAddr).IP.String()
			d.Close()
		}
		if ext != nil && !ext.IsUnspecified() {
			r.ExternalIP = ext.String()
		}
		if got != port {
			// the phones only know one port: a different one outside is no use to them
			r.Error = fmt.Sprintf("the router (%s) would forward port %d instead of %d; forward UDP port %d by hand", method, got, port, port)
			return r
		}
		r.Mapped = true
		return r
	}
	r.Error = "no PCP or NAT-PMP router answered (" + lastErr.Error() + ")"
	return r
}
