# perfboard's container image (L1-T5): the engine, the schematic worker it starts (perfboard-schematic, since 0.2.0),
# KiCad's libraries and data files they read, and the MCP adapter, for Claude Code and Claude Desktop over stdio.
# Built only by packaging/make-image.sh, which stages the build context from one commit's build (packaging/README.md).
# Not in it: Freerouting, KiCad's footprint libraries, any telemetry.

# The base, pinned by digest (ubuntu:24.04 of 2026-11-10, amd64), and the day of Ubuntu's archive the packages come
# from (snapshot.ubuntu.com), so two builds get the same package versions. A release moves both on purpose.
ARG BASE=docker.io/library/ubuntu:24.04@sha256:73b999393d07f2bf65a40373778a44dc9a6d54ad7718d29247d8ff9413c4d6a8
ARG UBUNTU_SNAPSHOT=20261118T000000Z

# apt reaches the snapshot over https, so it needs the certificate authorities first. A throwaway stage gets them
# from today's archive, and each apt step below reads them through a build mount, so they land in no layer.
# Every package of the image comes from the snapshot, ca-certificates and OpenSSL included.
FROM ${BASE} AS certificates
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates

FROM ${BASE} AS base
ARG UBUNTU_SNAPSHOT
RUN printf 'APT::Snapshot "%s";\n' "${UBUNTU_SNAPSHOT}" > /etc/apt/apt.conf.d/50perfboard-snapshot

# The two programs and KiCad's libraries find each other by a path relative to their own folder ($ORIGIN), not by
# the build machine's folders that the build wrote into them. The engine finds the worker beside itself in bin/.
FROM base AS programs
RUN --mount=type=bind,from=certificates,source=/etc/ssl/certs,target=/run/live-certs \
    apt-get -o Acquire::https::CaInfo=/run/live-certs/ca-certificates.crt -o Acquire::Retries=10 update \
    && apt-get -o Acquire::https::CaInfo=/run/live-certs/ca-certificates.crt install -y --no-install-recommends \
      patchelf \
    && rm -rf /var/lib/apt/lists/*
COPY programs/ /opt/perfboard/
RUN for program in /opt/perfboard/bin/perfboard-engine /opt/perfboard/bin/perfboard-schematic; do \
      patchelf --set-rpath '$ORIGIN/../lib' "$program"; \
    done \
    && for lib in /opt/perfboard/lib/*; do patchelf --set-rpath '$ORIGIN' "$lib"; done

FROM base
# The packages that own the system libraries `ldd` lists for the engine (L1-S2) and, since 0.2.0, for the schematic
# worker (its own: wxWidgets' web view with WebKitGTK, ODBC and SQLite; container-build.sh records each program's
# list), DejaVu as the one font (fontconfig falls back to it for any font a board names), and Python for the adapter
# (python3-venv only while building). The snapshot service answers 503 now and then (2026-11-30: up to 28 of 291
# packages in one build), so apt tries each download 10 times, and the downloads run in up to 6 passes, each fetching
# only what the last one missed, before the install (the package lists the same way).
# Then out again, each group measured in L1-T5 (packaging/README.md, "Size"): no file the engine, KiCad's libraries
# or the adapter link to is in them, and a session (open, DRC, route, picture, save) gives the same answers without
# them. A package whose doc folder is a link into a group's folder gets its own copy of its copyright file first,
# so every package left keeps its licence text. fontconfig's cache leaves too: it holds the build's times, and the engine makes its own for the 8 fonts in its
# home. dpkg removes the groups with --force-depends, so apt reports their dependents as broken: this image is not meant
# for adding packages to.
#   mesa: the GL drivers and LLVM (the engine never makes a GL context)    occt: OCCT's data files and its Draw tool
#   gui-data: icon themes and GTK's data                                    systemd: systemd and D-Bus
# Since 0.2.0 these stay, because the worker's WebKitGTK links them: ICU and libxml2 (the old "xml" group), and of the
# mesa group libgbm1, libx11-xcb1 and libelf1t64 (libraries only; the GL drivers still leave).
RUN --mount=type=bind,from=certificates,source=/etc/ssl/certs,target=/run/live-certs \
    apt="apt-get -o Acquire::https::CaInfo=/run/live-certs/ca-certificates.crt -o Acquire::Retries=10" \
    && lists=missing \
    && for pass in 1 2 3 4 5 6; do \
         if $apt update --error-on=any; then lists=read; break; fi; \
         echo "apt: pass $pass could not read every package list"; \
         [ "$pass" -eq 6 ] || sleep 30; \
       done \
    && [ "$lists" = read ] \
    && packages="libabsl20220623t64 libcares2 libcurl3t64-gnutls libcurl4t64 libfontconfig1 libfreeimage3 libfreetype6 \
      libgit2-1.7 libgl1 libglu1-mesa libglx0 libgomp1 libgrpc++1.51t64 libgrpc29t64 libgtk-3-0t64 \
      libharfbuzz0b libnng1 libnotify4 libnspr4 libnss3 libocct-data-exchange-7.6t64 \
      libocct-foundation-7.6t64 libocct-modeling-algorithms-7.6t64 libocct-modeling-data-7.6t64 \
      libocct-ocaf-7.6t64 libocct-visualization-7.6t64 libopengl0 libpoppler-glib8t64 libprotobuf32t64 \
      libre2-10 libsecret-1-0 libspnav0 libtbb12 libtbbmalloc2 libwxbase3.2-1t64 libwxgtk-gl3.2-1t64 \
      libwxgtk3.2-1t64 libxtst6 libcairo2 libpango-1.0-0 libpangocairo-1.0-0 libmbedtls14t64 libssh-4 \
      libwxgtk-webview3.2-1t64 libodbc2 libsqlite3-0 \
      fonts-dejavu-core python3 python3-venv ca-certificates" \
    && for pass in 1 2 3 4 5 6; do \
         $apt install -y --no-install-recommends --download-only $packages && break; \
         echo "apt: pass $pass left some downloads; the next one fetches only those"; \
         [ "$pass" -eq 6 ] || sleep 30; \
       done \
    && $apt install -y --no-install-recommends $packages \
    && for doc in /usr/share/doc/*; do \
         if [ -L "$doc" ] && [ -f "$doc/copyright" ]; then \
           cp "$doc/copyright" /tmp/copyright && rm "$doc" && mkdir "$doc" \
           && install -m 644 /tmp/copyright "$doc/copyright" && rm /tmp/copyright; \
         fi; \
       done \
    && dpkg --purge --force-depends \
      libllvm20 mesa-libgallium libgl1-mesa-dri libglx-mesa0 libvulkan1 libdrm-intel1 libdrm-amdgpu1 \
      libsensors5 libsensors-config libpciaccess0 libxshmfence1 libedit2 libxcb-dri3-0 \
      libxcb-present0 libxcb-sync1 libxcb-randr0 libxcb-xfixes0 libxcb-glx0 libxxf86vm1 \
      occt-misc libocct-draw-7.6t64 libtcl8.6 libtk8.6 \
      humanity-icon-theme adwaita-icon-theme ubuntu-mono hicolor-icon-theme gtk-update-icon-cache \
      libgtk-3-common shared-mime-info xkb-data \
      systemd libsystemd-shared systemd-dev libpam-systemd dbus dbus-bin dbus-daemon dbus-user-session \
      dbus-system-bus-common dbus-session-bus-common dconf-service dconf-gsettings-backend libcryptsetup12 \
      libdevmapper1.02.1 \
    && rm -rf /var/lib/apt/lists/* /var/cache/apt/* /var/log/apt /var/log/*.log /var/cache/debconf/*-old \
      /var/lib/dpkg/*-old /var/cache/ldconfig/aux-cache /etc/machine-id /var/lib/dbus/machine-id \
      /var/cache/fontconfig/*

# The adapter's packages from its uv.lock, hashes checked (the network is used only here, while building). pip and
# the venv's build packages leave afterwards. Bytecode written on the way (the packages' own build steps leave some,
# with their times in it) is removed: it is made once, below, by content hash, so two builds match.
COPY requirements.txt /tmp/requirements.txt
RUN python3 -m venv /opt/perfboard/venv \
    && /opt/perfboard/venv/bin/pip install --no-cache-dir --no-compile --only-binary :all: \
      --require-hashes -r /tmp/requirements.txt \
    && /opt/perfboard/venv/bin/pip uninstall --yes --quiet pip \
    && rm /tmp/requirements.txt \
    && find /opt/perfboard/venv -name __pycache__ -prune -exec rm -rf {} + \
    && dpkg --purge python3-venv python3.12-venv python3-pip-whl python3-setuptools-whl \
    && rm -rf /var/log/apt /var/log/*.log /var/cache/debconf/*-old /var/lib/dpkg/*-old /var/cache/ldconfig/aux-cache

COPY --from=programs /opt/perfboard/bin/perfboard-engine /opt/perfboard/bin/perfboard-schematic /opt/perfboard/bin/
COPY --from=programs /opt/perfboard/lib/ /opt/perfboard/lib/
# The rest of /opt/perfboard as make-image.sh staged it: schemas/ (KiCad finds its "build root" by these files,
# so KICAD_RUN_FROM_BUILD_DIR works here), the adapter in the repo's own layout, the entry point, VERSION, licenses/.
COPY opt/perfboard/ /opt/perfboard/
RUN /opt/perfboard/venv/bin/python -m compileall -q --invalidation-mode unchecked-hash \
      /opt/perfboard/venv /opt/perfboard/adapters

ARG PERFBOARD_VERSION=0.0.0-dev
ARG PERFBOARD_COMMIT=unknown
ARG PERFBOARD_SOURCE=unknown
LABEL org.opencontainers.image.title="perfboard" \
      org.opencontainers.image.description="perfboard's engine and MCP adapter, a beta: Claude routes and checks the KiCad board you placed; placing parts is experimental" \
      org.opencontainers.image.version="${PERFBOARD_VERSION}" \
      org.opencontainers.image.revision="${PERFBOARD_COMMIT}" \
      org.opencontainers.image.source="${PERFBOARD_SOURCE}" \
      org.opencontainers.image.licenses="GPL-3.0-or-later AND Apache-2.0"
ENV PATH=/opt/perfboard/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
    PYTHONPATH=/opt/perfboard/adapters/mcp/build/gen:/opt/perfboard/adapters/mcp/src \
    PYTHONDONTWRITEBYTECODE=1 \
    PERFBOARD_ENGINE=/opt/perfboard/bin/perfboard-engine
WORKDIR /
ENTRYPOINT ["/opt/perfboard/bin/perfboard"]
CMD ["mcp"]
