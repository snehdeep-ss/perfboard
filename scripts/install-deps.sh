#!/usr/bin/env bash
# System packages needed to build perfboard-engine (KiCad core, headless) on Ubuntu 24.04.
# Derived from KiCad's install-deps.sh, minus documentation/packaging tools.
set -euo pipefail
# glslang-tools and spirv-tools: KiCad's new GPU renderer needs these shader compilers to configure,
# even for our headless build (from KiCad pin 2e4a4a68, M4-T1). clang-format/clang-tidy 18 and clang-tools-18
# (clang-scan-deps, for the lint cache, M4-T2) are what scripts/lint.sh uses. It calls the plain names
# clang-format and clang-tidy, which the packages of those names provide (on Ubuntu 24.04 they are version 18);
# the versioned packages alone do not put them on PATH (found on the build machine, 2026-11-17).
# As root (in a build container, packaging/Dockerfile.build) there is no sudo to call.
SUDO=sudo
if [ "$(id -u)" -eq 0 ]; then
  SUDO=""
fi
$SUDO apt-get update
$SUDO apt-get install -y \
  build-essential cmake ninja-build ccache pkg-config gettext \
  libcairo2-dev libpng-dev libglu1-mesa-dev libgl1-mesa-dev libx11-dev mesa-common-dev \
  libgtk-3-dev libglm-dev libwxgtk3.2-dev libwxgtk-webview3.2-dev \
  libbz2-dev libssl-dev libzstd-dev zlib1g-dev python3-dev \
  libocct-modeling-algorithms-dev libocct-modeling-data-dev libocct-data-exchange-dev \
  libocct-visualization-dev libocct-foundation-dev libocct-ocaf-dev \
  libgit2-dev libsecret-1-dev libboost-all-dev libcurl4-openssl-dev libsqlite3-dev \
  libngspice0-dev unixodbc-dev libspnav-dev libnng-dev libprotobuf-dev protobuf-compiler \
  libgrpc++-dev protobuf-compiler-grpc \
  glslang-tools spirv-tools \
  clang-format clang-tidy clang-format-18 clang-tidy-18 clang-tools-18 \
  libzint-dev libpoppler-dev libpoppler-glib-dev libharfbuzz-dev libfontconfig-dev libfreetype-dev \
  fonts-dejavu-core  # the embedded-fonts test board uses "DejaVu Sans" (tests/boards/embedded-fonts)
echo "perfboard: dependencies installed"
