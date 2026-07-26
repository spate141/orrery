#!/usr/bin/env bash
# Clones and installs ESP-IDF (targeting esp32s3 only, to keep the install
# small) into ~/esp/esp-idf. Safe to re-run.
#
# Prerequisites: ./scripts/install-prereqs.sh (or the equivalent packages
# for your distro) must already be installed.
#
# Usage: ./scripts/install-esp-idf.sh [branch]
#   branch defaults to release/v5.3

set -euo pipefail

IDF_BRANCH="${1:-release/v5.3}"
IDF_DIR="$HOME/esp/esp-idf"

mkdir -p "$HOME/esp"

if [[ -d "$IDF_DIR/.git" ]]; then
    echo "ESP-IDF already cloned at $IDF_DIR, fetching updates..."
    git -C "$IDF_DIR" fetch origin "$IDF_BRANCH"
    git -C "$IDF_DIR" checkout "$IDF_BRANCH"
    git -C "$IDF_DIR" pull --ff-only origin "$IDF_BRANCH"
else
    echo "Cloning ESP-IDF ($IDF_BRANCH) into $IDF_DIR..."
    git clone -b "$IDF_BRANCH" --recursive https://github.com/espressif/esp-idf.git "$IDF_DIR"
fi

git -C "$IDF_DIR" submodule update --init --recursive

echo "Installing esp32s3 toolchain..."
"$IDF_DIR/install.sh" esp32s3

echo
echo "Done. To use idf.py in a new shell, run:"
echo "    source \$HOME/esp/esp-idf/export.sh"
echo
echo "Add this as an alias in ~/.bashrc if you'll use it often:"
echo "    alias get_idf='. \$HOME/esp/esp-idf/export.sh'"
