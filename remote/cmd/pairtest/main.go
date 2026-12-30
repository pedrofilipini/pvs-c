// SPDX-License-Identifier: AGPL-3.0-or-later

// pairtest does what the phone app does, from a computer on the home network: makes a key
// pair, pairs with pvsapp, brings up the tunnel, reads the phone summary through it and,
// unless -keep, removes itself again.
//
//	go run ./cmd/pairtest -url http://pi.local:8080 [-endpoint ip:port] [-keep] [-password pw]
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

// the dashboard password (admin_password), sent with every request when given
var password string

func getJSON(u string, out any) error {
	cl := http.Client{Timeout: 15 * time.Second}
	req, err := http.NewRequest("GET", u, nil)
	if err != nil {
		return err
	}
	if password != "" {
		req.Header.Set("X-Pvsapp-Password", url.QueryEscape(password))
	}
	resp, err := cl.Do(req)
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
	flag.StringVar(&password, "password", "", "the dashboard password, if pvsapp has admin_password set")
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

	// Show everything from the phone (/api/mobile/setting): signed with the pairing key, at
	// home and through the tunnel, never twice, never unsigned; left as it was found
	tun := fmt.Sprintf("http://127.0.0.1:%d", c.LocalPort())
	showEverything := func(b string) (bool, bool) {
		var s struct {
			Sources struct {
				ShowEverything bool `json:"show_everything"`
				PhoneCanChange bool `json:"phone_can_change"`
			} `json:"sources"`
		}
		if err := getJSON(b+"/api/mobile/summary", &s); err != nil {
			fail("summary: %v", err)
		}
		return s.Sources.ShowEverything, s.Sources.PhoneCanChange
	}
	setPath := func(on bool, t int64, sign string) string {
		v := "0"
		if on {
			v = "1"
		}
		mac, _ := tunnel.PairMac(sign, pr.ServerPublicKey, fmt.Sprintf("setting\nshow_everything\n%s\n%d", v, t))
		return fmt.Sprintf("/api/mobile/setting?name=show_everything&value=%s&t=%d&pub=%s&mac=%s", v, t, url.QueryEscape(pub), url.QueryEscape(mac))
	}
	was, can := showEverything(*base)
	if !can {
		fail("the summary says a phone can't change Show everything")
	}
	now := time.Now().Unix()
	p := setPath(!was, now, priv)
	var ok struct{ OK bool }
	if err := getJSON(*base+p, &ok); err != nil || !ok.OK {
		fail("set Show everything at home: %v", err)
	}
	if v, _ := showEverything(*base); v != !was {
		fail("Show everything didn't change")
	}
	if getJSON(*base+p, &ok) == nil {
		fail("the same request worked twice")
	}
	other, _, _ := tunnel.GenerateKey()
	if getJSON(*base+setPath(was, now+1, other), &ok) == nil {
		fail("a request signed with another key worked")
	}
	if getJSON(*base+setPath(was, now-600, priv), &ok) == nil {
		fail("a 10-minute-old request worked")
	}
	if err := getJSON(tun+setPath(was, now+2, priv), &ok); err != nil || !ok.OK {
		fail("set Show everything through the tunnel: %v", err)
	}
	if v, _ := showEverything(tun); v != was {
		fail("Show everything didn't change back")
	}
	log.Printf("Show everything from the phone: on/off at home and through the tunnel, replays and other keys refused (left %v)", was)

	// the electricity price, the same way: any valid price, nothing else; left as it was found
	price := func() string {
		var s struct {
			Money struct {
				Setting string `json:"setting"`
			} `json:"money"`
		}
		if err := getJSON(*base+"/api/mobile/summary", &s); err != nil {
			fail("summary: %v", err)
		}
		return s.Money.Setting
	}
	pricePath := func(v string, t int64) string {
		mac, _ := tunnel.PairMac(priv, pr.ServerPublicKey, fmt.Sprintf("setting\nelectricity_price\n%s\n%d", v, t))
		return fmt.Sprintf("/api/mobile/setting?name=electricity_price&value=%s&t=%d&pub=%s&mac=%s", v, t, url.QueryEscape(pub), url.QueryEscape(mac))
	}
	wasPrice := price()
	if wasPrice == "" {
		log.Print("electricity price: not in this pvsapp")
		return
	}
	for i, v := range []string{"17", "free", "1.2.3"} {
		if getJSON(*base+pricePath(v, now+3+int64(i)), &ok) == nil {
			fail("the price %q was accepted", v)
		}
	}
	for i, v := range []string{"0.123", "average", wasPrice} {
		b := *base
		if i == 1 {
			b = tun
		}
		if err := getJSON(b+pricePath(v, now+6+int64(i)), &ok); err != nil || !ok.OK {
			fail("set the electricity price to %s: %v", v, err)
		}
		if got := price(); got != v {
			fail("the electricity price is %q instead of %q", got, v)
		}
	}
	log.Printf("electricity price from the phone: set at home and through the tunnel, wrong ones refused (left %s)", wasPrice)
}
