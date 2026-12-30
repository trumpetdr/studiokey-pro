#!/bin/bash
set -euo pipefail

echo "================================================================"
echo "  StudioKey Pro — Instant Installer for Mac (M1/M2/M3/M4)"
echo "================================================================"

TMP_DIR="$(mktemp -d /tmp/studiokey-pro-install.XXXXXX)"
trap 'rm -rf "$TMP_DIR"' EXIT

echo "Downloading StudioKey Pro..."
git clone --depth 1 https://github.com/trumpetdr/studiokey-pro.git "$TMP_DIR/studiokey-pro" >/dev/null 2>&1

cd "$TMP_DIR/studiokey-pro"
chmod +x build-and-install-mac.sh Uninstall-StudioKey-Pro.command
./build-and-install-mac.sh

# Put a one-click Uninstaller right on the Desktop so rollback is always 1 double-click away
cp Uninstall-StudioKey-Pro.command "$HOME/Desktop/Uninstall StudioKey Pro.command"
chmod +x "$HOME/Desktop/Uninstall StudioKey Pro.command"

echo ""
echo "A one-click Uninstaller was also placed on your Desktop:"
echo "  ~/Desktop/Uninstall StudioKey Pro.command"
echo ""
echo "Restart OBS Studio, add 'StudioKey Pro (Broadcast Auto Chroma Key)'"
echo "to your Logitech webcam Filters, and click AUTO!"
