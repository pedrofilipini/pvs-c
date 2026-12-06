# Third-party notices

## pypvs

libpvs (`include/pvs.h` and the library in `src/`) is a C port of **pypvs 0.2.9**,
SunStrong Management's Python library for the PVS5/PVS6 local API, written by
Aleksandar Mitev.

* Source: https://github.com/SunStrong-Management/pypvs
* Ported files: `include/pvs.h`, `src/fcgi.c`, `src/pvs.c`, `src/updaters.c`,
  `src/models.c`, `src/websocket.c`, `src/util.c`
* Not from pypvs: `src/devices.c` (full device list), `src/json.c`, `src/compat.c`, the apps
  and everything else in this repository

pypvs is used under the following license:

```
MIT License

Copyright (c) 2025 SunStrong Management

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Remote access (Go): wireguard-go, gVisor, Go

pvsapp builds that include remote access, and the Android app, contain code compiled from
`remote/` together with these Go modules (versions in `remote/go.sum`):

| Component | Used for | License |
|---|---|---|
| [wireguard-go](https://git.zx2c4.com/wireguard-go) (`golang.zx2c4.com/wireguard`), Copyright (C) 2017-2025 WireGuard LLC | WireGuard | MIT |
| [gVisor](https://github.com/google/gvisor) (`gvisor.dev/gvisor`, netstack only), Copyright The gVisor Authors | TCP/IP stack inside the tunnel | Apache-2.0 |
| [Go](https://go.dev) runtime and standard library, `golang.org/x/crypto`, `x/net`, `x/sys`, `x/time`, `x/mobile` (Android binding), Copyright The Go Authors | runtime, cryptography | BSD-3-Clause |
| [google/btree](https://github.com/google/btree), Copyright Google Inc. | used by gVisor | Apache-2.0 |

The full license texts are in each module's source (`LICENSE`), for example in the Go module
cache after `go mod download` in `remote/`.

