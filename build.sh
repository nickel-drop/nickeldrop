#!/bin/sh
# Builds nickeldrop for Kobo e-readers (32-bit ARM, Linux, no C libraries) into dist/.
# Needs Go (https://go.dev/dl/). On Windows: build.ps1
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
mkdir -p "$root/dist"
cd "$root/nickeldrop"
GOOS=linux GOARCH=arm GOARM=7 CGO_ENABLED=0 go build -trimpath -ldflags="-s -w" -o "$root/dist/nickeldrop" .
echo "Built $root/dist/nickeldrop"
