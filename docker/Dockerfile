# SPDX-License-Identifier: AGPL-3.0-or-later
# pvsapp in a container: the minimal Linux version (../linux), with Away from home built in.
# From the top folder of pvs-c:
#
#   docker build -f docker/Dockerfile -t pvsapp .
#
# Run it with the host's network (docker/README.md explains why):
#
#   docker run -d --name pvsapp --network host -e TZ=America/Los_Angeles \
#     -v pvsapp-data:/data --restart unless-stopped pvsapp

# ---- build: the same Makefile as the Linux version, with Go for Away from home ----
FROM golang:1.27-bookworm AS go
FROM debian:bookworm-slim AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends build-essential libcurl4-openssl-dev libsqlite3-dev ca-certificates \
 && rm -rf /var/lib/apt/lists/*
COPY --from=go /usr/local/go /usr/local/go
ENV PATH=/usr/local/go/bin:$PATH
WORKDIR /src
COPY include include
COPY src src
COPY examples examples
COPY tests tests
COPY web web
COPY remote remote
COPY linux linux
COPY LICENSE LICENSE
# a Windows checkout has CRLF line endings: the build doesn't mind, the shell scripts would
RUN find . -type f \( -name '*.sh' -o -name Makefile \) -exec sed -i 's/\r$//' {} + \
 && cd linux && make -s && make -s test

# ---- run: only the program, the dashboard and the libraries it needs ----
FROM debian:bookworm-slim
RUN apt-get update \
 && apt-get install -y --no-install-recommends libcurl4 libsqlite3-0 ca-certificates tzdata \
 && rm -rf /var/lib/apt/lists/* \
 && useradd --system --uid 10001 --home-dir /data --shell /usr/sbin/nologin pvsapp \
 && mkdir /data && chown pvsapp:pvsapp /data
COPY --from=build /src/linux/build/pvsapp /src/linux/build/pvs-cli /opt/pvsapp/
COPY --from=build /src/linux/build/web /opt/pvsapp/web
COPY --from=build /src/linux/pvsapp.ini.example /src/LICENSE /opt/pvsapp/
COPY docker/entrypoint.sh /opt/pvsapp/entrypoint.sh
RUN sed -i 's/\r$//' /opt/pvsapp/entrypoint.sh && chmod 755 /opt/pvsapp/entrypoint.sh

# settings, database and the Away from home key all live in /data
VOLUME /data
USER pvsapp
WORKDIR /data
# the dashboard (TCP) and Away from home (UDP); with --network host these are the host's own ports
EXPOSE 8080/tcp 51820/udp
ENTRYPOINT ["/opt/pvsapp/entrypoint.sh"]

LABEL org.opencontainers.image.title="pvsapp" \
      org.opencontainers.image.description="Collector and web dashboard for SunPower/SunStrong PVS6 solar systems" \
      org.opencontainers.image.source="https://github.com/pedrofilipini/pvs-c" \
      org.opencontainers.image.licenses="AGPL-3.0-or-later"
