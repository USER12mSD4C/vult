#!/bin/sh

WAYLAND_PROTOCOLS=$(pkg-config --variable=pkgdatadir wayland-protocols 2>/dev/null)

mkdir -p protocols

if [ ! -f stb_image.h ]; then
    curl -fsSL "https://raw.githubusercontent.com/nothings/stb/master/stb_image.h" -o stb_image.h
fi

# Generate xdg-output
if [ -n "$WAYLAND_PROTOCOLS" ] && [ -f "$WAYLAND_PROTOCOLS/unstable/xdg-output/xdg-output-unstable-v1.xml" ]; then
    wayland-scanner private-code "$WAYLAND_PROTOCOLS/unstable/xdg-output/xdg-output-unstable-v1.xml" protocols/xdg-output-unstable-v1-protocol.c
    wayland-scanner client-header "$WAYLAND_PROTOCOLS/unstable/xdg-output/xdg-output-unstable-v1.xml" protocols/xdg-output-unstable-v1-client-protocol.h
else
    echo "xdg-output-unstable-v1.xml not found"
    exit 1
fi

# Generate xdg-shell (stable)
if [ -n "$WAYLAND_PROTOCOLS" ] && [ -f "$WAYLAND_PROTOCOLS/stable/xdg-shell/xdg-shell.xml" ]; then
    wayland-scanner private-code "$WAYLAND_PROTOCOLS/stable/xdg-shell/xdg-shell.xml" protocols/xdg-shell-protocol.c
    wayland-scanner client-header "$WAYLAND_PROTOCOLS/stable/xdg-shell/xdg-shell.xml" protocols/xdg-shell-client-protocol.h
else
    echo "xdg-shell.xml not found"
    exit 1
fi

# Search for wlr-layer-shell
WLR_XML=""
SEARCH_PATHS="
    /usr/share/wlr-protocols/unstable/wlr-layer-shell-unstable-v1.xml
    /usr/share/wayland-protocols/unstable/wlr-layer-shell-unstable-v1.xml
    /usr/local/share/wlr-protocols/unstable/wlr-layer-shell-unstable-v1.xml
    /usr/share/wlroots/unstable/wlr-layer-shell-unstable-v1.xml
    $WAYLAND_PROTOCOLS/unstable/wlr-layer-shell-unstable-v1.xml
"

for path in $SEARCH_PATHS; do
    if [ -f "$path" ]; then
        WLR_XML="$path"
        break
    fi
done

# Fallback: download from upstream
if [ -z "$WLR_XML" ]; then
    echo "wlr-layer-shell-unstable-v1.xml not found, downloading..."
    curl -fsSL "https://gitlab.freedesktop.org/wlroots/wlr-protocols/-/raw/master/unstable/wlr-layer-shell-unstable-v1.xml" -o protocols/wlr-layer-shell-unstable-v1.xml
    WLR_XML="protocols/wlr-layer-shell-unstable-v1.xml"
fi

wayland-scanner private-code "$WLR_XML" protocols/wlr-layer-shell-unstable-v1-protocol.c
wayland-scanner client-header "$WLR_XML" protocols/wlr-layer-shell-unstable-v1-client-protocol.h
wayland-scanner private-code "$WAYLAND_PROTOCOLS/stable/viewporter/viewporter.xml" protocols/viewporter-protocol.c
wayland-scanner client-header "$WAYLAND_PROTOCOLS/stable/viewporter/viewporter.xml" protocols/viewporter-client-protocol.h
wayland-scanner private-code "$WAYLAND_PROTOCOLS/staging/fractional-scale/fractional-scale-v1.xml" protocols/fractional-scale-v1-protocol.c
wayland-scanner client-header "$WAYLAND_PROTOCOLS/staging/fractional-scale/fractional-scale-v1.xml" protocols/fractional-scale-v1-client-protocol.h
