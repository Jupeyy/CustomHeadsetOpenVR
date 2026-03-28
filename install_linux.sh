#!/bin/bash
# Linux install script for CustomHeadsetOpenVR extended display mode
# This builds and installs the driver + Vulkan layer, and patches SteamVR
# to work in extended/desktop mode (bypassing broken DirectMode on NVIDIA).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
STEAM_DIR="${STEAM_DIR:-$HOME/.local/share/Steam}"
STEAMVR_DIR="$STEAM_DIR/steamapps/common/SteamVR"
DRIVER_DEST="$STEAMVR_DIR/drivers/CustomHeadsetOpenVR/bin/linux64"
LAYER_DEST="$HOME/.local/share/vulkan/implicit_layer.d"
LAUNCHER_SH="$STEAMVR_DIR/bin/linux64/vrcompositor-launcher.sh"
VRSETTINGS="$STEAM_DIR/config/steamvr.vrsettings"

RED='\033[0;31m'; GREEN='\033[0;32m'; YELLOW='\033[1;33m'; NC='\033[0m'
log() { echo -e "${GREEN}[install]${NC} $*"; }
warn() { echo -e "${YELLOW}[warn]${NC} $*"; }
err() { echo -e "${RED}[error]${NC} $*" >&2; }

# --- Checks ---
if [ ! -d "$STEAMVR_DIR" ]; then
    err "SteamVR not found at $STEAMVR_DIR"
    err "Set STEAM_DIR if Steam is installed elsewhere."
    exit 1
fi

# --- Build driver ---
log "Building driver..."
DRIVER_SRC="$SCRIPT_DIR/CustomHeadsetOpenVR"
mkdir -p "$DRIVER_SRC/build"
cd "$DRIVER_SRC/build"
cmake .. -DCMAKE_BUILD_TYPE=Release -Wno-dev 2>/dev/null
make -j"$(nproc)" 2>&1 | tail -3
DRIVER_SO="$DRIVER_SRC/build/libdriver_CustomHeadsetOpenVR.so"
if [ ! -f "$DRIVER_SO" ]; then
    err "Driver build failed"; exit 1
fi
log "Driver built: $DRIVER_SO"

# --- Build Vulkan layer ---
log "Building Vulkan layer..."
LAYER_SRC="$SCRIPT_DIR/VkLayerPresentFix"
mkdir -p "$LAYER_SRC/build"
cd "$LAYER_SRC/build"
cmake .. -DCMAKE_BUILD_TYPE=Release -Wno-dev 2>/dev/null
make -j"$(nproc)" 2>&1 | tail -3
LAYER_SO="$LAYER_SRC/build/VkLayer_steamvr_present_fix.so"
if [ ! -f "$LAYER_SO" ]; then
    err "Layer build failed"; exit 1
fi
log "Layer built: $LAYER_SO"

# --- Deploy driver ---
log "Installing driver to $DRIVER_DEST"
mkdir -p "$DRIVER_DEST"
cp "$DRIVER_SO" "$DRIVER_DEST/driver_CustomHeadsetOpenVR.so"

# --- Deploy Vulkan layer ---
log "Installing Vulkan layer to $LAYER_DEST"
mkdir -p "$LAYER_DEST"
cp "$LAYER_SO" "$LAYER_DEST/"
cp "$LAYER_SRC/VkLayer_steamvr_present_fix.json" "$LAYER_DEST/"

# --- Patch vrcompositor-launcher.sh ---
log "Patching $LAUNCHER_SH"
if [ ! -f "$LAUNCHER_SH" ]; then
    err "vrcompositor-launcher.sh not found at $LAUNCHER_SH"; exit 1
fi

# Backup original if not already backed up
if [ ! -f "$LAUNCHER_SH.orig" ]; then
    cp "$LAUNCHER_SH" "$LAUNCHER_SH.orig"
    log "Original backed up to $LAUNCHER_SH.orig"
fi

# Add our environment lines before the final exec line (if not already present)
if ! grep -q 'ENABLE_VK_LAYER_steamvr_present_fix' "$LAUNCHER_SH"; then
    # Insert before the last "exec" line
    sed -i '/^exec "\$ROOT\/vrcompositor-launcher"/i \
# CustomHeadsetOpenVR: Force X11 for extended desktop mode\
unset WAYLAND_DISPLAY\
# CustomHeadsetOpenVR: Reduce frame buffering\
export SDL_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR=1\
# CustomHeadsetOpenVR: Enable Vulkan present mode fix layer\
export ENABLE_VK_LAYER_steamvr_present_fix=1\
' "$LAUNCHER_SH"
    log "Patched launcher script"
else
    log "Launcher script already patched"
fi

# --- Patch steamvr.vrsettings ---
log "Configuring steamvr.vrsettings"
if [ -f "$VRSETTINGS" ]; then
    python3 -c "
import json, sys
with open('$VRSETTINGS') as f:
    d = json.load(f)
s = d.setdefault('steamvr', {})
s['disableAsync'] = True
s['motionSmoothing'] = False
s['motionSmoothingOverride'] = 0
s['additionalFramesToPredict'] = 0
# Per-app: disable interleaved reprojection for SteamVR Home
env = d.setdefault('openvr.tool.steamvr_environments', {})
env['disableAsync'] = True
with open('$VRSETTINGS', 'w') as f:
    json.dump(d, f, indent=3)
print('Settings updated')
" || warn "Could not update steamvr.vrsettings (SteamVR may not have been run yet)"
else
    warn "steamvr.vrsettings not found — run SteamVR once first, then re-run this script"
fi

log ""
log "Installation complete!"
log ""
log "Make sure your headset display is configured as an extended monitor."
log "Start SteamVR normally through Steam."
