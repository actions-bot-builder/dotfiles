#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$SCRIPT_DIR/build"
EFFECT_ID="thumbnailasidefork"

echo "==> Unloading effect from KWin..."
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect "$EFFECT_ID" 2>/dev/null || true

echo "==> Building..."
cd "$BUILD_DIR"
make -j"$(nproc)"

echo "==> Installing..."
sudo make install

echo "==> Reloading effect..."
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect "$EFFECT_ID"
qdbus6 org.kde.KWin /KWin reconfigure

echo "==> Verifying..."
if qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.listOfEffects | grep -q "^${EFFECT_ID}$"; then
	echo "OK: $EFFECT_ID reloaded"
else
	echo "ERROR: $EFFECT_ID not found after upgrade"
	exit 1
fi

echo "==> Done."
