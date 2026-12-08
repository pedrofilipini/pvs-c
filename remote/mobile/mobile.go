// SPDX-License-Identifier: AGPL-3.0-or-later

// Package remote is the phone's side of remote access, for the Android app:
//
//	gomobile bind -target=android -androidapi 26 -javapkg org.pvsc.solar.tunnel -o solar-remote.aar ./mobile
//
// The app calls NewKeyPair once when pairing, Mac to prove it holds the pairing secret, and
// Start / Stop around the time it is on screen (nothing runs in the background).
package remote

import "pvsc/remote/tunnel"

// KeyPair is a WireGuard key pair, base64.
type KeyPair struct {
	Private string
	Public  string
}

// NewKeyPair makes the phone's key pair. The private key never leaves the phone.
func NewKeyPair() (*KeyPair, error) {
	p, q, err := tunnel.GenerateKey()
	if err != nil {
		return nil, err
	}
	return &KeyPair{Private: p, Public: q}, nil
}

// Mac is HMAC-SHA256(secret, msg), as pvsapp checks it when pairing.
func Mac(secret, msg string) string { return tunnel.Mac(secret, msg) }

// Tunnel is a running connection to the home server.
type Tunnel struct{ c *tunnel.Client }

// Start connects to the home (endpoint "ip:port", resolved by the app) and opens the local
// listener; requests to http://127.0.0.1:LocalPort() reach pvsapp's dashboard at home.
func Start(privateKey, serverPublicKey, endpoint, tunnelIP string) (*Tunnel, error) {
	c, err := tunnel.StartClient(privateKey, serverPublicKey, endpoint, tunnelIP)
	if err != nil {
		return nil, err
	}
	return &Tunnel{c: c}, nil
}

// LocalPort is the port on 127.0.0.1 to send HTTP requests to.
func (t *Tunnel) LocalPort() int { return t.c.LocalPort() }

// LastHandshake is the unix time of the last completed handshake, 0 if none yet.
func (t *Tunnel) LastHandshake() int64 { return t.c.LastHandshake() }

// SetEndpoint switches to another address of the home ("ip:port").
func (t *Tunnel) SetEndpoint(endpoint string) error { return t.c.SetEndpoint(endpoint) }

// Stop closes the tunnel.
func (t *Tunnel) Stop() { t.c.Close() }

// PublicKey is the public key of a private one (the phone tells pvsapp which phone checks in).
func PublicKey(privateKey string) (string, error) { return tunnel.PublicKey(privateKey) }
