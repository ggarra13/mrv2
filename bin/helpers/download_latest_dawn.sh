#!/usr/bin/env bash
set -euo pipefail

# Download the latest Dawn Emdawnwebgpu package from GitHub.
# Usage: ./download_emdawnwebgpu.sh [destination-directory]

DEST="${1:-emdawnwebgpu}"
REPO="google/dawn"
API="https://api.github.com/repos/${REPO}/releases/latest"

command -v curl >/dev/null || {
    echo "Error: curl is required." >&2
    exit 1
}
command -v python3 >/dev/null || {
    echo "Error: python3 is required." >&2
    exit 1
}
command -v unzip >/dev/null || {
    echo "Error: unzip is required." >&2
    exit 1
}

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

echo "Querying latest Dawn release..."

curl -fsSL \
    -H "Accept: application/vnd.github+json" \
    -H "User-Agent: emdawnwebgpu-downloader" \
    "$API" -o "$TMP/release.json"

ASSET_URL="$(
    python3 - "$TMP/release.json" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as f:
    release = json.load(f)

assets = release.get("assets", [])

# Prefer the local package containing emdawnwebgpu.port.py.
matches = [
    a for a in assets
    if a["name"].startswith("emdawnwebgpu_pkg-")
    and a["name"].endswith(".zip")
]

if not matches:
    sys.exit("No emdawnwebgpu_pkg ZIP found in the latest release.")

print(matches[0]["browser_download_url"])
PY
)"

ASSET_NAME="${ASSET_URL##*/}"
ZIP="$TMP/$ASSET_NAME"

echo "Downloading $ASSET_NAME..."
curl -fL --retry 3 "$ASSET_URL" -o "$ZIP"

mkdir -p "$DEST"
unzip -o "$ZIP" -d "$DEST"

PORT="$(find "$DEST" -name emdawnwebgpu.port.py -type f -print -quit)"

if [[ -z "$PORT" ]]; then
    echo "Error: emdawnwebgpu.port.py not found after extraction." >&2
    exit 1
fi

echo
echo "Download and extraction complete."
echo "Port file: $PORT"
echo
echo "Use with emcc:"
echo "  --use-port=$PORT"
