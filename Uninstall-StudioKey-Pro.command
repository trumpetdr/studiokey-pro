#!/bin/bash
set -euo pipefail

echo "================================================================"
echo "  StudioKey Pro — Clean Uninstaller (macOS)"
echo "================================================================"

USER_PLUGIN="$HOME/Library/Application Support/obs-studio/plugins/studiokey-pro.plugin"
SYS_PLUGIN="/Library/Application Support/obs-studio/plugins/studiokey-pro.plugin"
CONFIG_DIR="$HOME/Library/Application Support/obs-studio/plugin_config/studiokey-pro"

removed=0
if [ -d "$USER_PLUGIN" ]; then
    rm -rf "$USER_PLUGIN"
    echo "Removed user plugin: $USER_PLUGIN"
    removed=1
fi
if [ -d "$SYS_PLUGIN" ]; then
    sudo rm -rf "$SYS_PLUGIN"
    echo "Removed system plugin: $SYS_PLUGIN"
    removed=1
fi
if [ -d "$CONFIG_DIR" ]; then
    rm -rf "$CONFIG_DIR"
    echo "Removed saved clean plate & config: $CONFIG_DIR"
    removed=1
fi

if [ "$removed" -eq 0 ]; then
    echo "StudioKey Pro was already uninstalled."
fi

echo ""
echo "Done! Your original OBS settings and filters were never modified."
echo "Restart OBS Studio and re-enable your original Chroma Key filter if desired."
read -n 1 -s -r -p "Press any key to close..."
echo ""
