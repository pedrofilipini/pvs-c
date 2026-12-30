# Minimal macOS version of pvsapp (headless collector + web dashboard).
#
#   make                 build into ./build: pvsapp, pvs-cli, test_unit, web/
#   make test            build and run the offline unit tests
#   sudo make install    install to /usr/local/pvsapp and set up the launchd service
#   sudo make uninstall  remove the program and the service (keeps settings, database and log)
#
# Needs only Apple's Command Line Tools (compiler, make, and the libcurl and SQLite
# that come with macOS):   xcode-select --install
# See README.md in this folder.

CC      ?= cc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -I../include -I../src -pthread
LDLIBS   = -lcurl -lsqlite3 -lm -pthread

# pvsapp's version: the same as the Linux version's (../linux/Makefile); the Windows app's is
# in ../windows/app/pvsapp.rc
VERSION  = 0.4.10

B        = build
PREFIX  ?= /usr/local/pvsapp
DATADIR ?= /usr/local/var/pvsapp
PLIST    = /Library/LaunchDaemons/com.pvsapp.collector.plist
# the service runs as the user who typed "sudo make install"
RUN_USER ?= $(SUDO_USER)

# the shared library (../src) plus the macOS network transport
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
REMOTE_LIBS   = $(REMOTE_LIB) -framework CoreFoundation -framework Security
$(info Away from home: built in (Go $(patsubst go%,%,$(word 3,$(shell $(GO) version)))))
else ifeq ($(GO),)
$(info Away from home: not built in (Go not found, see README.md))
else
$(info Away from home: not built in (REMOTE=0))
endif

$(B)/libpvsremote.a: $(wildcard ../remote/*/*.go) ../remote/go.mod ../remote/go.sum | $(B)
	cd ../remote && CGO_ENABLED=1 $(GO) build -buildmode=c-archive -trimpath -ldflags="-s -w" -o $(abspath $@) ./capi

$(B)/pvsapp: pvsapp.c Makefile httpd.c ../src/pvsapp_mdns.c ../src/pvsapp_mdns.h ../src/pvsapp_mobile.inc ../src/pvsapp_panels.inc ../src/pvsapp_sources.inc ../src/pvsapp_history.inc ../src/pvsapp_map.inc ../src/pvsapp_groups.inc ../src/pvsapp_money.inc ../src/pvsapp_prices.inc $(B)/libpvs.a $(HEADERS) ../src/pvsapp_remote.inc ../src/pvsapp_refind.inc $(REMOTE_LIB)
	$(CC) $(CFLAGS) $(REMOTE_CFLAGS) -DPVSAPP_VERSION='"$(VERSION)"' pvsapp.c httpd.c ../src/pvsapp_mdns.c $(B)/libpvs.a $(REMOTE_LIBS) $(LDLIBS) -o $@

$(B)/pvs-cli: ../examples/pvs_cli.c $(B)/libpvs.a
	$(CC) $(CFLAGS) $< $(B)/libpvs.a $(LDLIBS) -o $@

$(B)/test_unit: ../tests/test_unit.c ../src/pvsapp_prices.inc $(B)/libpvs.a
	$(CC) $(CFLAGS) $< $(B)/libpvs.a $(LDLIBS) -o $@

# the dashboard is shared with the other versions (../web)
web: | $(B)
	mkdir -p $(B)/web
	cp ../web/* $(B)/web/

test: $(B)/test_unit
	./$(B)/test_unit

# Program in $(PREFIX); database and log in $(DATADIR), owned by $(RUN_USER), who runs it.
# An existing $(PREFIX)/pvsapp.ini is never overwritten.
install: all
	@if [ -z "$(RUN_USER)" ] || [ "$(RUN_USER)" = root ]; then \
	  echo "Run it as: sudo make install   (from your own account; the service runs as you)"; \
	  echo "or choose the user:  sudo make install RUN_USER=name"; exit 1; fi
	install -d -m 755 $(PREFIX) $(PREFIX)/web
	install -m 755 $(B)/pvsapp $(B)/pvs-cli $(PREFIX)/
	install -m 644 $(B)/web/* $(PREFIX)/web/
	install -m 644 pvsapp.ini.example README.md $(PREFIX)/
	test -f $(PREFIX)/pvsapp.ini || install -m 600 -o $(RUN_USER) pvsapp.ini.example $(PREFIX)/pvsapp.ini
	install -d -m 755 -o $(RUN_USER) $(DATADIR)
	touch $(DATADIR)/pvsapp.log
	chown $(RUN_USER) $(DATADIR)/pvsapp.log
	sed 's|__USER__|$(RUN_USER)|' com.pvsapp.collector.plist > $(PLIST)
	chown root:wheel $(PLIST)
	chmod 644 $(PLIST)
	@echo
	@echo "Installed in $(PREFIX); the service will run as $(RUN_USER). Next:"
	@echo "  1. optional: settings in $(PREFIX)/pvsapp.ini (with host empty, pvsapp finds the PVS itself)"
	@echo "  2. sudo launchctl bootstrap system $(PLIST)"
	@echo "  3. tail -f $(DATADIR)/pvsapp.log        (follow the log)"

uninstall:
	-launchctl bootout system/com.pvsapp.collector
	rm -f $(PLIST)
	rm -rf $(PREFIX)/web
	rm -f $(PREFIX)/pvsapp $(PREFIX)/pvs-cli $(PREFIX)/pvsapp.ini.example $(PREFIX)/README.md
	@echo "Kept: $(PREFIX)/pvsapp.ini (your settings) and $(DATADIR) (your database and log)."

clean:
	rm -rf $(B)

.PHONY: all web test install uninstall clean
