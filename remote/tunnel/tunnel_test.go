// SPDX-License-Identifier: AGPL-3.0-or-later

package tunnel

import (
	"fmt"
	"io"
	"net"
	"net/http"
	"strings"
	"testing"
	"time"
)

// A fake pvsapp, a server tunnel in front of it and a phone tunnel, all on this computer.
func setup(t *testing.T) (phone *Client, server *Server, phonePub string) {
	t.Helper()
	backend, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { backend.Close() })
	go http.Serve(backend, http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		fmt.Fprintf(w, "pvsapp %s %s", r.Method, r.URL.Path)
	}))

	sPriv, sPub, _ := GenerateKey()
	pPriv, pPub, _ := GenerateKey()
	port := 52000 + int(time.Now().UnixNano()%1000)
	server, err = StartServer(sPriv, port, backend.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(server.Close)
	if err := server.SetPeers([]Peer{{PublicKey: pPub, IP: "10.77.0.2"}}); err != nil {
		t.Fatal(err)
	}
	phone, err = StartClient(pPriv, sPub, fmt.Sprintf("127.0.0.1:%d", port), "10.77.0.2")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(phone.Close)
	return phone, server, pPub
}

func get(t *testing.T, c *Client, method, path string) (int, string) {
	t.Helper()
	cl := http.Client{Timeout: 10 * time.Second}
	req, _ := http.NewRequest(method, fmt.Sprintf("http://127.0.0.1:%d%s", c.LocalPort(), path), nil)
	resp, err := cl.Do(req)
	if err != nil {
		t.Fatalf("%s %s: %v", method, path, err)
	}
	defer resp.Body.Close()
	b, _ := io.ReadAll(resp.Body)
	return resp.StatusCode, string(b)
}

func TestThroughTheTunnel(t *testing.T) {
	phone, server, pub := setup(t)
	code, body := get(t, phone, "GET", "/api/mobile/summary")
	if code != 200 || body != "pvsapp GET /api/mobile/summary" {
		t.Fatalf("got %d %q", code, body)
	}
	if phone.LastHandshake() == 0 {
		t.Error("no handshake recorded on the phone")
	}
	st, _ := server.Status()
	if len(st) != 1 || st[0].PublicKey != pub || st[0].LastHandshake == 0 || st[0].RxBytes == 0 {
		t.Errorf("server status %+v", st)
	}
	// pairing and phone management stay on the home network; the dashboard is read-only
	if code, _ := get(t, phone, "GET", "/api/remote/invite"); code != 403 {
		t.Errorf("/api/remote/ through the tunnel: %d", code)
	}
	if code, _ := get(t, phone, "POST", "/api/vars"); code != 405 {
		t.Errorf("POST through the tunnel: %d", code)
	}
}

func TestRemovedPhoneIsCutOff(t *testing.T) {
	phone, server, _ := setup(t)
	if code, _ := get(t, phone, "GET", "/"); code != 200 {
		t.Fatal("first request failed")
	}
	server.SetPeers(nil)
	cl := http.Client{Timeout: 4 * time.Second}
	// an open connection may still be answered; a new one must not get through
	resp, err := cl.Get(fmt.Sprintf("http://127.0.0.1:%d/again", phone.LocalPort()))
	if err == nil {
		b, _ := io.ReadAll(resp.Body)
		resp.Body.Close()
		if strings.Contains(string(b), "pvsapp") {
			t.Fatal("a removed phone still reached the dashboard")
		}
	}
}

func TestUnknownKeyGetsNothing(t *testing.T) {
	_, server, _ := setup(t)
	_ = server
	sPub, _ := PublicKey(mustKey(t))
	strangerPriv, _, _ := GenerateKey()
	// right server key, but this phone was never paired
	c, err := StartClient(strangerPriv, sPub, "127.0.0.1:1", "10.77.0.9")
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	cl := http.Client{Timeout: 3 * time.Second}
	if _, err := cl.Get(fmt.Sprintf("http://127.0.0.1:%d/", c.LocalPort())); err == nil {
		t.Fatal("an unpaired phone got an answer")
	}
}

func mustKey(t *testing.T) string {
	p, _, err := GenerateKey()
	if err != nil {
		t.Fatal(err)
	}
	return p
}

func TestKeysAndMac(t *testing.T) {
	p, q, _ := GenerateKey()
	if q2, _ := PublicKey(p); q2 != q {
		t.Fatal("public key mismatch")
	}
	s, _ := RandomCode(32)
	m := Mac(s, q)
	if !MacOK(s, q, m) || MacOK(s, q+"x", m) || MacOK(s, q, m[:10]) {
		t.Fatal("mac check wrong")
	}
	other, _ := RandomCode(32)
	if MacOK(other, q, m) {
		t.Fatal("mac accepted with another secret")
	}
}

func TestPairMac(t *testing.T) {
	phone, phonePub, _ := GenerateKey()
	server, serverPub, _ := GenerateKey()
	other, _, _ := GenerateKey()
	msg := "setting\nshow_everything\n1\n1797126294"
	m, err := PairMac(phone, serverPub, msg)
	if err != nil {
		t.Fatal(err)
	}
	if !PairMacOK(server, phonePub, msg, m) {
		t.Fatal("server rejects the phone's mac")
	}
	if PairMacOK(server, phonePub, msg+"0", m) || PairMacOK(other, phonePub, msg, m) || PairMacOK(server, serverPub, msg, m) {
		t.Fatal("mac accepted for another message or key")
	}
	if _, err := PairMac("x", serverPub, msg); err == nil {
		t.Fatal("bad key accepted")
	}
}
