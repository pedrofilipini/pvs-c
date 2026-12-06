// SPDX-License-Identifier: AGPL-3.0-or-later

// pairtest does what the phone app does, from a computer on the home network: makes a key
// pair, pairs with pvsapp, brings up the tunnel, reads the phone summary through it and,
// unless -keep, removes itself again.
//
//	go run ./cmd/pairtest -url http://pi.local:8080 [-endpoint ip:port] [-keep]
//
// By default the tunnel goes to the dashboard's own host (on the home network); give
// -endpoint the public address to test the way in from outside.
package main

import (
	"encoding/json"
	"flag"
	"fmt"
	"io"
	"log"
	"net"
	"net/http"
	"net/url"
	"os"
	"strconv"
	"time"

	"pvsc/remote/tunnel"
)

func getJSON(u string, out any) error {
	cl := http.Client{Timeout: 15 * time.Second}
	resp, err := cl.Get(u)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	b, _ := io.ReadAll(resp.Body)
	if resp.StatusCode != 200 {
		return fmt.Errorf("%s: HTTP %d %s", u, resp.StatusCode, b)
	}
	return json.Unmarshal(b, out)
}

func main() {
	base := flag.String("url", "http://pi.local:8080", "pvsapp dashboard on the home network")
	endpoint := flag.String("endpoint", "", "WireGuard address to use (default: dashboard host)")
	keep := flag.Bool("keep", false, "stay paired")
	flag.Parse()
	log.SetFlags(0)

	var st struct {
		Running bool   `json:"running"`
		Error   string `json:"error"`
		Token   string `json:"token"`
		Port    int    `json:"port"`
	}
	if err := getJSON(*base+"/api/remote/status", &st); err != nil {
		log.Fatal(err)
	}
	if !st.Running {
		log.Fatalf("remote access is not running: %s", st.Error)
	}
	var inv struct{ Secret string }
	if err := getJSON(*base+"/api/remote/invite?token="+st.Token, &inv); err != nil {
		log.Fatal(err)
	}
	priv, pub, _ := tunnel.GenerateKey()
	q := url.Values{"pub": {pub}, "name": {"pairtest"}, "mac": {tunnel.Mac(inv.Secret, pub)}}
	var pr struct {
		ServerPublicKey string   `json:"server_public_key"`
		TunnelIP        string   `json:"tunnel_ip"`
		Port            int      `json:"port"`
		Endpoints       []string `json:"endpoints"`
	}
	if err := getJSON(*base+"/api/remote/pair?"+q.Encode(), &pr); err != nil {
		log.Fatal(err)
	}
	log.Printf("paired as %s; server key %s…; public endpoints %v", pr.TunnelIP, pr.ServerPublicKey[:8], pr.Endpoints)
	// the same code must not pair a second phone
	if err := getJSON(*base+"/api/remote/pair?"+q.Encode(), &pr); err == nil {
		log.Print("FAIL: the pairing code worked twice")
		os.Exit(1)
	}
	// remove the test phone again, also when a check below fails
	cleanup := func() {
		if *keep {
			return
		}
		var r struct{ Removed int }
		if err := getJSON(*base+"/api/remote/remove?token="+st.Token+"&pub="+url.QueryEscape(pub), &r); err != nil || r.Removed != 1 {
			log.Printf("FAIL: remove: %v %+v", err, r)
			os.Exit(1)
		}
		log.Print("removed again")
	}
	fail := func(format string, a ...any) {
		log.Printf("FAIL: "+format, a...)
		cleanup()
		os.Exit(1)
	}
	defer cleanup()
	ep := *endpoint
	if ep == "" {
		u, _ := url.Parse(*base)
		ips, err := net.LookupIP(u.Hostname())
		if err != nil {
			fail("%v", err)
		}
		for _, ip := range ips {
			if ip.To4() != nil {
				ep = net.JoinHostPort(ip.String(), strconv.Itoa(pr.Port))
				break
			}
		}
	}
	c, err := tunnel.StartClient(priv, pr.ServerPublicKey, ep, pr.TunnelIP)
	if err != nil {
		fail("%v", err)
	}
	defer c.Close()
	t0 := time.Now()
	var sum map[string]any
	if err := getJSON(fmt.Sprintf("http://127.0.0.1:%d/api/mobile/summary", c.LocalPort()), &sum); err != nil {
		fail("through the tunnel (%s): %v", ep, err)
	}
	log.Printf("through the tunnel via %s: /api/mobile/summary OK in %v (%d fields)", ep, time.Since(t0).Round(time.Millisecond), len(sum))
	cl := http.Client{Timeout: 10 * time.Second}
	if resp, err := cl.Get(fmt.Sprintf("http://127.0.0.1:%d/api/remote/status", c.LocalPort())); err == nil {
		resp.Body.Close()
		if resp.StatusCode != 403 {
			fail("/api/remote/status through the tunnel gave %d", resp.StatusCode)
		}
		log.Print("/api/remote/ refused through the tunnel, as it should be")
	}
	var eps struct{ Endpoints []string }
	if err := getJSON(fmt.Sprintf("http://127.0.0.1:%d/api/mobile/endpoints", c.LocalPort()), &eps); err != nil {
		fail("endpoints: %v", err)
	}
}
