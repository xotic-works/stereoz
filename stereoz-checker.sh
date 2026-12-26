#!/usr/bin/env bash
# ==============================================================================
# X.Otic : StereOZ v3.0.0-beta — Dependency Checker
# Checks required build/runtime dependencies and optional feature backends.
# ==============================================================================

set -u

APP_NAME="X.Otic : StereOZ"
APP_VERSION="3.0.0-beta"

# Colors (disabled if stdout is not a TTY)
if [[ -t 1 ]]; then
    C_RESET="\033[0m"
    C_BOLD="\033[1m"
    C_GREEN="\033[32m"
    C_RED="\033[31m"
    C_YELLOW="\033[33m"
    C_PURPLE="\033[35m"
else
    C_RESET=""
    C_BOLD=""
    C_GREEN=""
    C_RED=""
    C_YELLOW=""
    C_PURPLE=""
fi

MISSING_REQUIRED=0
MISSING_OPTIONAL=0

ok()   { printf "  ${C_GREEN}[OK]${C_RESET}      %-32s %s\n" "$1" "$2"; }
fail() { printf "  ${C_RED}[MISSING]${C_RESET} %-32s %s\n" "$1" "$2"; MISSING_REQUIRED=$((MISSING_REQUIRED + 1)); }
opt()  { printf "  ${C_YELLOW}[OPT]${C_RESET}     %-32s %s\n" "$1" "$2"; MISSING_OPTIONAL=$((MISSING_OPTIONAL + 1)); }

check_cmd_req() {
    local cmd="$1"
    local label="$2"
    if command -v "$cmd" >/dev/null 2>&1; then
        ok "$label" "($(command -v "$cmd"))"
    else
        fail "$label" "not found in \$PATH"
    fi
}

check_cmd_opt() {
    local cmd="$1"
    local label="$2"
    local reason="$3"
    if command -v "$cmd" >/dev/null 2>&1; then
        ok "$label" "($(command -v "$cmd"))"
    else
        opt "$label" "missing — $reason"
    fi
}

check_pkg_req() {
    local pkg="$1"
    local label="$2"
    if pkg-config --exists "$pkg" 2>/dev/null; then
        local ver
        ver="$(pkg-config --modversion "$pkg" 2>/dev/null || echo "installed")"
        ok "$label" "(v$ver)"
    else
        fail "$label" "pkg-config module '$pkg' not found"
    fi
}

check_any_builder() {
    if command -v ninja >/dev/null 2>&1; then
        ok "Build tool (ninja)" "($(command -v ninja))"
    elif command -v make >/dev/null 2>&1; then
        ok "Build tool (make)" "($(command -v make))"
    else
        fail "Build tool (ninja/make)" "neither ninja nor make found"
    fi
}

printf "${C_BOLD}${C_PURPLE}%s v%s — Dependency Checker${C_RESET}\n" "$APP_NAME" "$APP_VERSION"
printf "============================================================\n\n"

# 1. Required Build Tools
printf "${C_BOLD}1. Required Build Tools${C_RESET}\n"
if command -v g++ >/dev/null 2>&1; then
    ok "C++ compiler (g++)" "($(g++ -dumpfullversion -dumpversion 2>/dev/null || echo "found"))"
elif command -v clang++ >/dev/null 2>&1; then
    ok "C++ compiler (clang++)" "($(command -v clang++))"
else
    fail "C++ compiler (g++/clang++)" "no C++20 compiler found"
fi
check_cmd_req "cmake" "CMake"
check_any_builder
check_cmd_req "pkg-config" "pkg-config"
printf "\n"

# 2. Required Libraries (Qt6 & TagLib)
printf "${C_BOLD}2. Required Libraries (Build & Runtime)${C_RESET}\n"
if command -v pkg-config >/dev/null 2>&1; then
    check_pkg_req "Qt6Core"       "Qt6 Core"
    check_pkg_req "Qt6Gui"        "Qt6 Gui"
    check_pkg_req "Qt6Widgets"    "Qt6 Widgets"
    check_pkg_req "Qt6Multimedia" "Qt6 Multimedia"
    check_pkg_req "Qt6Network"    "Qt6 Network"
    check_pkg_req "Qt6DBus"       "Qt6 DBus (MPRIS)"
    check_pkg_req "Qt6Concurrent" "Qt6 Concurrent"
    check_pkg_req "taglib"        "TagLib"
    check_pkg_req "libavformat"   "FFmpeg libavformat"
    check_pkg_req "libavcodec"    "FFmpeg libavcodec"
    check_pkg_req "libavutil"     "FFmpeg libavutil"
    check_pkg_req "libswresample" "FFmpeg libswresample"
else
    fail "Library checks" "skipped because pkg-config is missing"
fi
printf "\n"

# 3. Optional Dependencies (Feature Backends)
printf "${C_BOLD}3. Optional Dependencies (Not required for local playback)${C_RESET}\n"
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists rubberband 2>/dev/null; then
    ok "Rubber Band Library" "(v$(pkg-config --modversion rubberband 2>/dev/null || echo "installed"))"
else
    opt "Rubber Band Library" "missing — Mashup Songs will use varispeed pitch fallback"
fi
check_cmd_opt "yt-dlp" "yt-dlp" "needed only for Music Downloader"
check_cmd_opt "ffmpeg" "ffmpeg" "needed for Music Downloader & Music Cutter"
printf "\n"

# Summary
printf "============================================================\n"
if [[ "$MISSING_REQUIRED" -eq 0 ]]; then
    printf "${C_GREEN}${C_BOLD}Result: READY TO BUILD AND RUN!${C_RESET}\n"
else
    printf "${C_RED}${C_BOLD}Result: %d required dependenc(ies) missing.${C_RESET}\n" "$MISSING_REQUIRED"
    printf "\nQuick install hints:\n"
    printf "  Debian / Ubuntu:\n"
    printf "    sudo apt install build-essential cmake ninja-build pkg-config \\\\\n"
    printf "      qt6-base-dev qt6-multimedia-dev libtag1-dev \\\\\n"
    printf "      libavformat-dev libavcodec-dev libavutil-dev libswresample-dev\n"
    printf "  Arch Linux:\n"
    printf "    sudo pacman -S base-devel cmake ninja pkgconf qt6-base qt6-multimedia taglib ffmpeg\n"
fi

if [[ "$MISSING_OPTIONAL" -gt 0 ]]; then
    printf "\n${C_YELLOW}Note:${C_RESET} %d optional backend(s) missing.\n" "$MISSING_OPTIONAL"
    printf "  Core local playback & Audio Effects work fine without them.\n"
    printf "  To enable independent Mashup pitch shifting, Music Downloader & Music Cutter:\n"
    printf "    Debian / Ubuntu : sudo apt install librubberband-dev yt-dlp ffmpeg\n"
    printf "    Arch Linux      : sudo pacman -S rubberband yt-dlp ffmpeg\n"
fi

exit "$MISSING_REQUIRED"
