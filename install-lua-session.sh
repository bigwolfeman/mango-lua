#!/bin/bash
# Install mango-lua alongside upstream mango.
# Run with: sudo ./install-lua-session.sh
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="$SCRIPT_DIR/build"

if [ ! -f "$BUILD_DIR/mango" ]; then
    echo "ERROR: Build not found at $BUILD_DIR/mango"
    echo "Run 'ninja -C build' first."
    exit 1
fi

# Install binary as mango-lua (not replacing upstream mango)
install -Dm755 "$BUILD_DIR/mango" /usr/local/bin/mango-lua
echo "Installed /usr/local/bin/mango-lua"

# Create session file
cat > /usr/share/wayland-sessions/mango-lua.desktop << 'EOF'
[Desktop Entry]
Encoding=UTF-8
Name=Mango (Lua)
DesktopNames=mango;wlroots
Comment=MangoWC with Lua plugin system
Exec=mango-lua
Icon=mango
Type=Application
EOF
echo "Installed /usr/share/wayland-sessions/mango-lua.desktop"

# Use the same portals config as upstream mango
if [ ! -f /usr/share/xdg-desktop-portal/mango-lua-portals.conf ]; then
    cp /usr/share/xdg-desktop-portal/mango-portals.conf \
       /usr/share/xdg-desktop-portal/mango-lua-portals.conf 2>/dev/null || true
fi

echo ""
echo "Done. You now have two session options:"
echo "  - Mango        (upstream, /usr/bin/mango)"
echo "  - Mango (Lua)  (your fork, /usr/local/bin/mango-lua)"
echo ""
echo "Both read ~/.config/mango/config.conf"
echo "Only Mango (Lua) loads ~/.config/mango/lua/init.lua"
