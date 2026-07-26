#!/usr/bin/env bash
# Installs Linux/WSL system packages required to build ESP-IDF for the
# ESP32-S3. Safe to re-run; apt skips anything already installed.
#
# Usage: ./scripts/install-prereqs.sh

set -euo pipefail

if [[ "$(uname -s)" != "Linux" ]]; then
    echo "This script is for Linux/WSL. On macOS, use: brew install cmake ninja dfu-util" >&2
    exit 1
fi

if ! command -v apt-get >/dev/null 2>&1; then
    echo "This script assumes a Debian/Ubuntu apt-based distro." >&2
    exit 1
fi

PACKAGES=(
    git
    wget
    flex
    bison
    gperf
    python3
    python3-venv
    python3-pip
    cmake
    ninja-build
    ccache
    libffi-dev
    libssl-dev
    dfu-util
    libusb-1.0-0
)

echo "Installing: ${PACKAGES[*]}"
sudo apt-get update
sudo apt-get install -y "${PACKAGES[@]}"

echo
echo "Done. Next: ./scripts/install-esp-idf.sh"
