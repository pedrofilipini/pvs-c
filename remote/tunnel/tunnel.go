// SPDX-License-Identifier: AGPL-3.0-or-later

// Package tunnel is the remote-access core shared by pvsapp (the home server) and the phone
// app: standard WireGuard (wireguard-go) running entirely in user space, with its own TCP/IP
// stack (gVisor netstack), so neither side needs admin rights, a driver or a system VPN.
//
// Home server: the tunnel address 10.77.0.1 has one listener, port 80, a reverse proxy to
// pvsapp's own HTTP server that lets through only GET requests and never /api/remote/
// (pairing and phone management stay on the home network). Nothing else at home is
// reachable through the tunnel.
//
// Phone: the tunnel has the phone's address (10.77.0.N) and a local TCP listener on
// 127.0.0.1 that forwards each connection through the tunnel to 10.77.0.1:80, so the app
// makes ordinary HTTP requests to 127.0.0.1:<port>.
//
// See docs/REMOTE.md.
package tunnel

import (
	"context"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httputil"
	"net/netip"
	"net/url"
	"strconv"
	"strings"
	"sync"
	"time"

	"golang.org/x/crypto/curve25519"
	"golang.zx2c4.com/wireguard/conn"
	"golang.zx2c4.com/wireguard/device"
	"golang.zx2c4.com/wireguard/tun/netstack"
)

const (
	// ServerIP is pvsapp's address inside the tunnel; phones get 10.77.0.2 and up.
	ServerIP = "10.77.0.1"
	// MTU small enough for mobile networks and other VPNs the packets may travel through.
	MTU = 1280
)

// ---- keys and pairing codes ----

// GenerateKey returns a new WireGuard key pair, base64 like the wg tool prints them.
func GenerateKey() (priv, pub string, err error) {
	var k [32]byte
	if _, err = rand.Read(k[:]); err != nil {
		return
	}
	k[0] &= 248
	k[31] = (k[31] & 127) | 64
	p, err := curve25519.X25519(k[:], curve25519.Basepoint)
	if err != nil {
		return
	}
	return base64.StdEncoding.EncodeToString(k[:]), base64.StdEncoding.EncodeToString(p), nil
}

// PublicKey derives the public key from a base64 private key.
func PublicKey(priv string) (string, error) {
	k, err := decodeKey(priv)
	if err != nil {
		return "", err
	}
	p, err := curve25519.X25519(k, curve25519.Basepoint)
	if err != nil {
		return "", err
	}
	return base64.StdEncoding.EncodeToString(p), nil
}

func decodeKey(s string) ([]byte, error) {
	b, err := base64.StdEncoding.DecodeString(strings.TrimSpace(s))
	if err != nil || len(b) != 32 {
		return nil, errors.New("not a WireGuard key")
	}
	return b, nil
}

func hexKey(s string) (string, error) {
	b, err := decodeKey(s)
	if err != nil {
		return "", err
	}
	return hex.EncodeToString(b), nil
}

// RandomCode returns n random bytes as URL-safe base64 (a pairing secret).
func RandomCode(n int) (string, error) {
	b := make([]byte, n)
	if _, err := rand.Read(b); err != nil {
		return "", err
	}
	return base64.RawURLEncoding.EncodeToString(b), nil
}

// Mac is HMAC-SHA256(secret, msg) as URL-safe base64: the phone proves it holds the pairing
// secret without sending it.
func Mac(secret, msg string) string {
	key, _ := base64.RawURLEncoding.DecodeString(secret)
	m := hmac.New(sha256.New, key)
	m.Write([]byte(msg))
	return base64.RawURLEncoding.EncodeToString(m.Sum(nil))
}

// MacOK checks a Mac in constant time.
func MacOK(secret, msg, mac string) bool {
	got, err := base64.RawURLEncoding.DecodeString(mac)
	if err != nil {
		return false
	}
	want, _ := base64.RawURLEncoding.DecodeString(Mac(secret, msg))
	return hmac.Equal(got, want)
}

// pairKey is the secret a paired phone and pvsapp share without ever sending it: X25519 of
// one side's private key with the other side's public key (the same on both sides), turned
// into a key for this one use with HMAC, so it is never the key WireGuard works with.
func pairKey(priv, peerPub string) ([]byte, error) {
	k, err := decodeKey(priv)
	if err != nil {
		return nil, err
	}
	p, err := decodeKey(peerPub)
	if err != nil {
		return nil, err
	}
	s, err := curve25519.X25519(k, p)
	if err != nil {
		return nil, err
	}
	m := hmac.New(sha256.New, s)
	m.Write([]byte("pvsapp phone request v1"))
	return m.Sum(nil), nil
}

// PairMac is what a paired phone sends with a change (a setting): HMAC-SHA256 of msg with
// the shared pairing key, URL-safe base64. The phone passes its private key and pvsapp's
// public key; pvsapp checks it with PairMacOK (its private key, the phone's public key).
func PairMac(priv, peerPub, msg string) (string, error) {
	key, err := pairKey(priv, peerPub)
	if err != nil {
		return "", err
	}
	m := hmac.New(sha256.New, key)
	m.Write([]byte(msg))
	return base64.RawURLEncoding.EncodeToString(m.Sum(nil)), nil
}

// PairMacOK checks a PairMac in constant time.
func PairMacOK(priv, peerPub, msg, mac string) bool {
	got, err := base64.RawURLEncoding.DecodeString(mac)
	if err != nil {
		return false
	}
	want, err := PairMac(priv, peerPub, msg)
	if err != nil {
		return false
	}
	w, _ := base64.RawURLEncoding.DecodeString(want)
	return hmac.Equal(got, w)
}

// ---- WireGuard device ----

// ClientLog, when set, receives the phone tunnel's WireGuard messages (handshakes, send errors)
// and its own (failed dials). The Android library sends them to logcat.
var ClientLog func(string)

func newDevice(addr string, errorf func(string), verbosef func(string)) (*device.Device, *netstack.Net, error) {
	a, err := netip.ParseAddr(addr)
	if err != nil {
		return nil, nil, err
	}
	tun, tnet, err := netstack.CreateNetTUN([]netip.Addr{a}, nil, MTU)
	if err != nil {
		return nil, nil, err
	}
	logger := &device.Logger{
		Verbosef: device.DiscardLogf,
		Errorf: func(f string, args ...any) {
			if errorf != nil {
				errorf(fmt.Sprintf(f, args...))
			}
		},
	}
	if verbosef != nil {
		logger.Verbosef = func(f string, args ...any) { verbosef(fmt.Sprintf(f, args...)) }
	}
	return device.NewDevice(tun, conn.NewDefaultBind(), logger), tnet, nil
}

// PeerStatus is what WireGuard knows about one peer.
type PeerStatus struct {
	PublicKey     string `json:"public_key"`
	Endpoint      string `json:"endpoint,omitempty"`
	LastHandshake int64  `json:"last_handshake"` // unix seconds, 0 = never
	RxBytes       uint64 `json:"rx_bytes"`
	TxBytes       uint64 `json:"tx_bytes"`
}

func peerStatus(dev *device.Device) ([]PeerStatus, error) {
	text, err := dev.IpcGet()
	if err != nil {
		return nil, err
	}
	var out []PeerStatus
	var cur *PeerStatus
	for _, line := range strings.Split(text, "\n") {
		k, v, ok := strings.Cut(line, "=")
		if !ok {
			continue
		}
		switch k {
		case "public_key":
			b, _ := hex.DecodeString(v)
			out = append(out, PeerStatus{PublicKey: base64.StdEncoding.EncodeToString(b)})
			cur = &out[len(out)-1]
		case "endpoint":
			if cur != nil {
				cur.Endpoint = v
			}
		case "last_handshake_time_sec":
			if cur != nil {
				cur.LastHandshake, _ = strconv.ParseInt(v, 10, 64)
			}
		case "rx_bytes":
			if cur != nil {
				cur.RxBytes, _ = strconv.ParseUint(v, 10, 64)
			}
		case "tx_bytes":
			if cur != nil {
				cur.TxBytes, _ = strconv.ParseUint(v, 10, 64)
			}
		}
	}
	return out, nil
}

// ---- home server ----

// Peer is a paired phone: its public key and its tunnel address.
type Peer struct {
	PublicKey string
	IP        string
}

// Server is pvsapp's end of the tunnel.
type Server struct {
	dev  *device.Device
	srv  *http.Server
	mu   sync.Mutex
	errs []string
}

// StartServer starts WireGuard on UDP port and serves the dashboard at the tunnel address,
// proxied to target ("127.0.0.1:8080").
func StartServer(priv string, port int, target string) (*Server, error) {
	hk, err := hexKey(priv)
	if err != nil {
		return nil, err
	}
	s := &Server{}
	dev, tnet, err := newDevice(ServerIP, s.logError, nil)
	if err != nil {
		return nil, err
	}
	if err := dev.IpcSet(fmt.Sprintf("private_key=%s\nlisten_port=%d\n", hk, port)); err != nil {
		dev.Close()
		return nil, fmt.Errorf("UDP port %d: %w", port, err)
	}
	if err := dev.Up(); err != nil {
		dev.Close()
		return nil, err
	}
	ln, err := tnet.ListenTCP(&net.TCPAddr{Port: 80})
	if err != nil {
		dev.Close()
		return nil, err
	}
	proxy := httputil.NewSingleHostReverseProxy(&url.URL{Scheme: "http", Host: target})
	proxy.ErrorHandler = func(w http.ResponseWriter, r *http.Request, err error) {
		http.Error(w, "pvsapp's dashboard did not answer", http.StatusBadGateway)
	}
	handler := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Method != http.MethodGet && r.Method != http.MethodHead {
			http.Error(w, "read-only", http.StatusMethodNotAllowed)
			return
		}
		if strings.HasPrefix(r.URL.Path, "/api/remote/") {
			http.Error(w, "pairing and phone management only from the home network", http.StatusForbidden)
			return
		}
		r.Header.Del("X-Forwarded-For")
		proxy.ServeHTTP(w, r)
	})
	s.dev = dev
	s.srv = &http.Server{Handler: handler, ReadHeaderTimeout: 15 * time.Second, IdleTimeout: 60 * time.Second}
	go s.srv.Serve(ln)
	return s, nil
}

func (s *Server) logError(m string) {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.errs = append(s.errs, time.Now().Format("2006-01-02 15:04:05 ")+m)
	if len(s.errs) > 20 {
		s.errs = s.errs[len(s.errs)-20:]
	}
}

// Errors returns the last WireGuard error messages.
func (s *Server) Errors() []string {
	s.mu.Lock()
	defer s.mu.Unlock()
	return append([]string(nil), s.errs...)
}

// SetPeers replaces the paired phones; it takes effect at once (a removed phone is cut off).
func (s *Server) SetPeers(peers []Peer) error {
	var b strings.Builder
	b.WriteString("replace_peers=true\n")
	for _, p := range peers {
		hk, err := hexKey(p.PublicKey)
		if err != nil {
			continue
		}
		fmt.Fprintf(&b, "public_key=%s\nreplace_allowed_ips=true\nallowed_ip=%s/32\n", hk, p.IP)
	}
	return s.dev.IpcSet(b.String())
}

// Status lists every peer with its last handshake and traffic.
func (s *Server) Status() ([]PeerStatus, error) { return peerStatus(s.dev) }

// Close stops the tunnel.
func (s *Server) Close() {
	if s.srv != nil {
		s.srv.Close()
	}
	if s.dev != nil {
		s.dev.Close()
	}
}

// ---- phone ----

// Client is the phone's end of the tunnel.
type Client struct {
	dev       *device.Device
	serverHex string
	ln        net.Listener
	cancel    context.CancelFunc
}

// StartClient connects to the home server (serverPub at endpoint "ip:port") with the phone's
// key and tunnel address, and opens the local listener (LocalPort).
func StartClient(priv, serverPub, endpoint, tunnelIP string) (*Client, error) {
	hk, err := hexKey(priv)
	if err != nil {
		return nil, err
	}
	sk, err := hexKey(serverPub)
	if err != nil {
		return nil, err
	}
	dev, tnet, err := newDevice(tunnelIP, ClientLog, ClientLog)
	if err != nil {
		return nil, err
	}
	cfg := fmt.Sprintf("private_key=%s\npublic_key=%s\nallowed_ip=%s/32\npersistent_keepalive_interval=25\n", hk, sk, ServerIP)
	if endpoint != "" {
		cfg += "endpoint=" + endpoint + "\n"
	}
	if err := dev.IpcSet(cfg); err != nil {
		dev.Close()
		return nil, err
	}
	if err := dev.Up(); err != nil {
		dev.Close()
		return nil, err
	}
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		dev.Close()
		return nil, err
	}
	ctx, cancel := context.WithCancel(context.Background())
	c := &Client{dev: dev, serverHex: sk, ln: ln, cancel: cancel}
	target := netip.AddrPortFrom(netip.MustParseAddr(ServerIP), 80)
	go func() {
		for {
			local, err := ln.Accept()
			if err != nil {
				return
			}
			go func() {
				defer local.Close()
				dctx, dcancel := context.WithTimeout(ctx, 15*time.Second)
				remote, err := tnet.DialContextTCPAddrPort(dctx, target)
				dcancel()
				if err != nil {
					if ClientLog != nil {
						ClientLog("dial home through the tunnel: " + err.Error())
					}
					return
				}
				defer remote.Close()
				done := make(chan struct{}, 2)
				go func() { io.Copy(remote, local); done <- struct{}{} }()
				go func() { io.Copy(local, remote); done <- struct{}{} }()
				select {
				case <-done:
				case <-ctx.Done():
				}
			}()
		}
	}()
	return c, nil
}

// LocalPort is the port of the local listener on 127.0.0.1.
func (c *Client) LocalPort() int { return c.ln.Addr().(*net.TCPAddr).Port }

// SetEndpoint points the tunnel at another address of the home ("ip:port").
func (c *Client) SetEndpoint(endpoint string) error {
	return c.dev.IpcSet(fmt.Sprintf("public_key=%s\nendpoint=%s\n", c.serverHex, endpoint))
}

// LastHandshake is when the tunnel last completed a handshake (unix seconds, 0 = never).
func (c *Client) LastHandshake() int64 {
	st, err := peerStatus(c.dev)
	if err != nil || len(st) == 0 {
		return 0
	}
	return st[0].LastHandshake
}

// Close stops the tunnel and the local listener.
func (c *Client) Close() {
	c.cancel()
	c.ln.Close()
	c.dev.Close()
}
