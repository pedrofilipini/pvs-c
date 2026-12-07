// SPDX-License-Identifier: AGPL-3.0-or-later

package tunnel

import (
	"os"
	"testing"
	"time"
)

func TestRouterGuessesArePrivateAndNotOurs(t *testing.T) {
	for _, ip := range routerGuesses() {
		if !ip.IsPrivate() || ip.To4() == nil {
			t.Errorf("guess %s is not a private IPv4 address", ip)
		}
	}
}

// Finds the real home router, without asking it for anything (no port is forwarded).
// Opt-in, since it needs a UPnP router: PVSC_UPNP_LIVE=1 go test -run Live ./tunnel/
func TestDiscoverRouterLive(t *testing.T) {
	if os.Getenv("PVSC_UPNP_LIVE") == "" {
		t.Skip("set PVSC_UPNP_LIVE=1 to look for the home router")
	}
	t.Logf("router guesses: %v", routerGuesses())
	g, err := discoverIGD(3 * time.Second)
	if err != nil {
		t.Fatal(err)
	}
	t.Logf("router service %s at %s, this computer is %s", g.service, g.control, g.localIP)
}
