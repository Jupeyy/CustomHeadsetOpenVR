#!/bin/bash
# Patches SteamVR files to fix extended display mode on Linux (XWayland + NVIDIA).
#
# Problem: SteamVR's compositor uses XPresent for frame timing in extended mode.
# On XWayland+KWin, XPresent delivers wrong timing → compositor drops to ~5.6fps.
#
# This script:
# 1. Binary-patches vrcompositor's BCanWaitForPresent() to return False,
#    bypassing XPresent timing entirely.
# 2. Patches vrcompositor-launcher.sh to force X11 mode and enable the Vulkan layer.
# 3. Configures steamvr.vrsettings to disable prediction/throttling.
#
# NOTE: The binary patch targets the symbol _ZN2vr13CHmdWindowSDL18BCanWaitForPresentEv
#       which is auto-detected from the symbol table. After a SteamVR update, re-run
#       this script — it will find the new offset automatically.
#       If Valve strips the symbol table or renames the function, manual intervention needed.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
STEAM_DIR="${STEAM_DIR:-$HOME/.local/share/Steam}"
STEAMVR_DIR="$STEAM_DIR/steamapps/common/SteamVR"
COMPOSITOR="$STEAMVR_DIR/bin/linux64/vrcompositor"
LAUNCHER_SH="$STEAMVR_DIR/bin/linux64/vrcompositor-launcher.sh"
VRSETTINGS="$STEAM_DIR/config/steamvr.vrsettings"

RED='\033[0;31m'; GREEN='\033[0;32m'; YELLOW='\033[1;33m'; NC='\033[0m'
log() { echo -e "${GREEN}[patch]${NC} $*"; }
warn() { echo -e "${YELLOW}[warn]${NC} $*"; }
err() { echo -e "${RED}[error]${NC} $*" >&2; }

# --- Check SteamVR exists ---
if [ ! -f "$COMPOSITOR" ]; then
    err "vrcompositor not found at $COMPOSITOR"
    err "Set STEAM_DIR if Steam is installed elsewhere."
    exit 1
fi

# ============================================================
# 1. Binary-patch vrcompositor: BCanWaitForPresent → return False
# ============================================================
# Function: _ZN2vr13CHmdWindowSDL18BCanWaitForPresentEv
# Offset:   0x0d5110
# Original: 48 8b 07  (mov (%rdi),%rax — start of function)
# Patched:  31 c0 c3  (xor %eax,%eax; ret — return 0/False)
#
# This forces the compositor to skip the XPresent timing path which is
# broken on XWayland, producing 22ms/333ms alternating intervals.

SYMBOL="_ZN2vr13CHmdWindowSDL18BCanWaitForPresentEv"
ORIGINAL_BYTES="488b07"
PATCHED_BYTES="31c0c3"

log "Checking vrcompositor binary at $COMPOSITOR"

# Auto-detect function offset from symbol table (survives SteamVR updates)
PATCH_OFFSET=$(nm "$COMPOSITOR" 2>/dev/null | awk "/ $SYMBOL\$/ {print \"0x\" \$1}")
if [ -z "$PATCH_OFFSET" ]; then
    err "Symbol $SYMBOL not found in vrcompositor."
    err "The binary may be stripped or the function was renamed/removed."
    exit 1
fi
log "Found BCanWaitForPresent at offset $PATCH_OFFSET"

# Read current bytes at the patch offset
CURRENT_BYTES=$(xxd -s "$PATCH_OFFSET" -l 3 -p "$COMPOSITOR" | tr -d '[:space:]')

if [ "$CURRENT_BYTES" = "$PATCHED_BYTES" ]; then
    log "vrcompositor already patched (BCanWaitForPresent → return False)"
elif [ "$CURRENT_BYTES" = "$ORIGINAL_BYTES" ]; then
    # Backup before patching
    if [ ! -f "$COMPOSITOR.orig.bak" ]; then
        cp "$COMPOSITOR" "$COMPOSITOR.orig.bak"
        log "Backed up original to $COMPOSITOR.orig.bak"
    fi
    # Apply patch: xor %eax,%eax; ret (return False)
    python3 -c "
with open('$COMPOSITOR', 'r+b') as f:
    f.seek($PATCH_OFFSET)
    f.write(bytes([0x31, 0xc0, 0xc3]))
print('Patched BCanWaitForPresent at offset $PATCH_OFFSET')
"
    # Verify
    VERIFY=$(xxd -s "$PATCH_OFFSET" -l 3 -p "$COMPOSITOR" | tr -d '[:space:]')
    if [ "$VERIFY" = "$PATCHED_BYTES" ]; then
        log "vrcompositor patched successfully"
    else
        err "Patch verification failed! Got: $VERIFY"
        exit 1
    fi
else
    warn "Unexpected bytes at offset $PATCH_OFFSET: $CURRENT_BYTES"
    warn "Expected $ORIGINAL_BYTES (unpatched) or $PATCHED_BYTES (patched)."
    warn "The function prologue may have changed in this SteamVR version."
    exit 1
fi

# ============================================================
# 2. Patch vrcompositor-launcher.sh
# ============================================================
log "Checking vrcompositor-launcher.sh"

if [ ! -f "$LAUNCHER_SH" ]; then
    err "vrcompositor-launcher.sh not found at $LAUNCHER_SH"
    exit 1
fi

# Backup original
if [ ! -f "$LAUNCHER_SH.orig" ]; then
    cp "$LAUNCHER_SH" "$LAUNCHER_SH.orig"
    log "Backed up original to $LAUNCHER_SH.orig"
fi

if grep -q 'CustomHeadsetOpenVR' "$LAUNCHER_SH"; then
    log "vrcompositor-launcher.sh already patched"
else
    # Insert our lines before the final "exec" line
    sed -i '/^exec "\$ROOT\/vrcompositor-launcher"/i \
# CustomHeadsetOpenVR: Force X11 for extended desktop mode\
unset WAYLAND_DISPLAY\
# CustomHeadsetOpenVR: Reduce frame buffering\
export SDL_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR=1\
# CustomHeadsetOpenVR: Enable Vulkan present mode fix layer\
export ENABLE_VK_LAYER_steamvr_present_fix=1\
' "$LAUNCHER_SH"
    log "Patched vrcompositor-launcher.sh"
fi

# ============================================================
# 3. Configure steamvr.vrsettings
# ============================================================
log "Configuring steamvr.vrsettings"

if [ -f "$VRSETTINGS" ]; then
    python3 -c "
import json
with open('$VRSETTINGS') as f:
    d = json.load(f)
s = d.setdefault('steamvr', {})
s['disableAsync'] = True
s['motionSmoothing'] = False
s['motionSmoothingOverride'] = 0
s['additionalFramesToPredict'] = 0
s['framesToThrottle'] = 0
with open('$VRSETTINGS', 'w') as f:
    json.dump(d, f, indent=3)
print('steamvr.vrsettings updated')
" || warn "Could not update steamvr.vrsettings"
else
    warn "steamvr.vrsettings not found — run SteamVR once first, then re-run this script"
fi

log ""
log "SteamVR patched for extended display mode!"
