# Minimal Linux version of pvsapp (headless collector + web dashboard).
#
#   make                 build into ./build: pvsapp, pvs-cli, test_unit, web/
#   make test            build and run the offline unit tests
#   sudo make install    install to /opt/pvsapp and set up the systemd service
#   sudo make uninstall  remove the program and the service (keeps the database)
#   make deb             build into ./build a Debian package (.deb) of the same files: see deb/
#
# Needs: gcc, make, libcurl and SQLite development files
#   sudo apt install build-essential libcurl4-openssl-dev libsqlite3-dev
# See README.md in this folder.

CC      ?= gcc
CFLAGS  ?= -O2 -g
# -Wno-format-truncation: snprintf is used on purpose to cut over-long text to its buffer
CFLAGS  += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -D_GNU_SOURCE -I../include -I../src -pthread
LDLIBS   = -lcurl -lm -pthread

# pvsapp's version (the Windows app's is in ../windows/app/pvsapp.rc)
VERSION  = 0.4.10
# the Debian package's revision: raise it when only the package changes (deb/), back to 1
# with a new VERSION. The package's version is VERSION-DEB_REVISION (0.4.2-2).
DEB_REVISION = 1

B        = build
PREFIX  ?= /opt/pvsapp
DATADIR ?= /var/lib/pvsapp

# the shared library (../src) plus the Linux network transport
LIBSRC   = ../src/compat.c ../src/util.c ../src/json.c ../src/fcgi.c ../src/models.c \
           ../src/updaters.c ../src/pvs.c ../src/websocket.c ../src/devices.c ../src/pvs_find.c http_curl.c
LIBOBJ   = $(patsubst %.c,$(B)/%.o,$(notdir $(LIBSRC)))
HEADERS  = ../include/pvs.h ../src/pvs_internal.h ../src/compat.h httpd.h

vpath %.c ../src .

all: $(B)/pvsapp $(B)/pvs-cli $(B)/test_unit web

$(B):
	mkdir -p $(B)

$(B)/%.o: %.c $(HEADERS) | $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/libpvs.a: $(LIBOBJ)
	ar rcs $@ $^

# Remote access for the phone app (WireGuard, ../remote) is written in Go. With Go installed
# (go on the PATH or in /usr/local/go) it is built in; without it, or with REMOTE=0, pvsapp
# is built without remote access.
GO      ?= $(shell command -v go 2>/dev/null || ls /usr/local/go/bin/go 2>/dev/null)
REMOTE  ?= $(if $(GO),1,0)
ifeq ($(REMOTE),1)
REMOTE_LIB    = $(B)/libpvsremote.a
REMOTE_CFLAGS = -DPVS_REMOTE -I$(B)
REMOTE_LIBS   = $(REMOTE_LIB) -ldl
$(info Away from home: built in (Go $(patsubst go%,%,$(word 3,$(shell $(GO) version)))))
else ifeq ($(GO),)
$(info Away from home: not built in (Go not found, see README.md))
else
$(info Away from home: not built in (REMOTE=0))
endif

$(B)/libpvsremote.a: $(wildcard ../remote/*/*.go) ../remote/go.mod ../remote/go.sum | $(B)
	cd ../remote && CGO_ENABLED=1 $(GO) build -buildmode=c-archive -trimpath -ldflags="-s -w" -o $(abspath $@) ./capi

$(B)/pvsapp: pvsapp.c Makefile httpd.c ../src/pvsapp_mdns.c ../src/pvsapp_mdns.h ../src/pvsapp_mobile.inc ../src/pvsapp_panels.inc ../src/pvsapp_sources.inc ../src/pvsapp_history.inc ../src/pvsapp_map.inc ../src/pvsapp_groups.inc ../src/pvsapp_money.inc ../src/pvsapp_prices.inc $(B)/libpvs.a $(HEADERS) ../src/pvsapp_remote.inc ../src/pvsapp_refind.inc $(REMOTE_LIB)
	$(CC) $(CFLAGS) $(REMOTE_CFLAGS) -DPVSAPP_VERSION='"$(VERSION)"' pvsapp.c httpd.c ../src/pvsapp_mdns.c $(B)/libpvs.a $(REMOTE_LIBS) -lsqlite3 $(LDLIBS) -o $@

$(B)/pvs-cli: ../examples/pvs_cli.c $(B)/libpvs.a
	$(CC) $(CFLAGS) $< $(B)/libpvs.a $(LDLIBS) -o $@

$(B)/test_unit: ../tests/test_unit.c ../src/pvsapp_prices.inc $(B)/libpvs.a
	$(CC) $(CFLAGS) $< $(B)/libpvs.a $(LDLIBS) -o $@

# the dashboard is shared with the Windows version (../web)
web: | $(B)
	mkdir -p $(B)/web
	cp ../web/* $(B)/web/

test: $(B)/test_unit
	./$(B)/test_unit

# Debian package: build/pvsapp_$(VERSION)-$(DEB_REVISION)_<architecture>.deb (deb/make-deb.sh)
deb: all
	sh deb/make-deb.sh $(VERSION)-$(DEB_REVISION)

# Program in $(PREFIX), database in $(DATADIR), run by the system user "pvsapp".
# An existing $(PREFIX)/pvsapp.ini is never overwritten.
install: all
	id -u pvsapp >/dev/null 2>&1 || useradd --system --no-create-home --home-dir $(DATADIR) --shell /usr/sbin/nologin pvsapp
	install -d $(PREFIX) $(PREFIX)/web
	install -m 755 $(B)/pvsapp $(B)/pvs-cli $(PREFIX)/
	install -m 644 $(B)/web/* $(PREFIX)/web/
	install -m 644 pvsapp.ini.example README.md $(PREFIX)/
	test -f $(PREFIX)/pvsapp.ini || install -m 640 -g pvsapp pvsapp.ini.example $(PREFIX)/pvsapp.ini
	install -m 644 pvsapp.service /etc/systemd/system/pvsapp.service
	systemctl daemon-reload
	@echo
	@echo "Installed in $(PREFIX). Next:"
	@echo "  1. set host (and http_bind) in $(PREFIX)/pvsapp.ini"
	@echo "  2. sudo systemctl enable --now pvsapp"
	@echo "  3. journalctl -u pvsapp -f        (follow the log)"

uninstall:
	-systemctl disable --now pvsapp
	rm -f /etc/systemd/system/pvsapp.service
	systemctl daemon-reload
	rm -rf $(PREFIX)/web
	rm -f $(PREFIX)/pvsapp $(PREFIX)/pvs-cli $(PREFIX)/pvsapp.ini.example $(PREFIX)/README.md
	@echo "Kept: $(PREFIX)/pvsapp.ini (your settings) and $(DATADIR) (your database)."

clean:
	rm -rf $(B)

.PHONY: all web test deb install uninstall clean
