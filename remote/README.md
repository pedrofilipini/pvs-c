# remote: WireGuard for the phone app

The remote-access core, in Go: [wireguard-go](https://git.zx2c4.com/wireguard-go) with
gVisor's userspace network stack, so neither side needs root, a kernel module or a VPN
permission. Why it is built this way: [docs/REMOTE.md](../docs/REMOTE.md).

| Folder | What |
|---|---|
| `tunnel/` | Both sides: `StartServer` (home: WireGuard on a UDP port, and inside the tunnel a read-only proxy to the dashboard at `10.77.0.1:80`), `StartClient` (phone: forwards `127.0.0.1:<port>` into the tunnel), keys, the pairing MAC, UPnP-IGD port mapping (the router is asked both network-wide and directly, so a firewall treating the network as Public doesn't hide its answer), PCP and NAT-PMP when UPnP fails (`natpmp.go`), and the computer's public IPv6 addresses and UPnP IPv6 pinholes (`ipv6.go`). Tests: `go test ./tunnel` (`PVSC_UPNP_LIVE=1` also asks the home router, without forwarding anything). |
| `capi/` | C functions for pvsapp (`pvs_remote_start`, `_set_peers`, `_status`, ...), built as a C archive. Used by `src/pvsapp_remote.inc`. |
| `mobile/` | The phone side for Android, built with gomobile. |
| `cmd/pairtest/` | Pairs with a running pvsapp like the phone does, reads the summary through the tunnel and removes itself again: `go run ./cmd/pairtest -url http://pi.local:8080`. |

## Building

Go 1.26 or newer, and a C compiler for cgo.

* **pvsapp** builds this by itself when Go is installed: `make` in `linux/` or `macos/`
  (Go on the PATH or in `/usr/local/go`), `build.bat` in `windows/` (Go on the PATH, MinGW gcc).
  Without Go, pvsapp is built without remote access (`make REMOTE=0` forces that).
* **Android library** (only needed after changing the Go code; the built `.aar` is in
  `android/app/libs/`):

  ```
  go install golang.org/x/mobile/cmd/gomobile@latest golang.org/x/mobile/cmd/gobind@latest
  ANDROID_HOME=<sdk> ANDROID_NDK_HOME=<sdk>/ndk/<version> \
    gomobile bind -target=android/arm64,android/amd64 -androidapi 26 \
    -javapkg org.pvsc.solar.tunnel -ldflags="-s -w" -o ../android/app/libs/solar-remote.aar ./mobile
  ```

Licenses of the Go modules: [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).
