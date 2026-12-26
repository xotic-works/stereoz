#!/usr/bin/env bash
# ==============================================================================
# X.Otic : StereOZ — Build & Install Script
# Checks required build dependencies, compiles the binary, and installs the
# executable, desktop entry, and scalable SVG icon system-wide.
#
# Usage:
#   ./install.sh                  # Installs binary to /usr/local/bin
#   PREFIX=/usr ./install.sh      # Installs binary to /usr/bin
# ==============================================================================

set -euo pipefail

APP_NAME="X.Otic : StereOZ"
BIN_NAME="xotic-stereoz"
DESKTOP_FILE="xotic-stereoz.desktop"
ICON_FILE="stereoz.svg"

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${PROJECT_DIR}/build"
PREFIX="${PREFIX:-/usr/local}"
BIN_DEST="${PREFIX}/bin"
DESKTOP_DEST="/usr/share/applications"
ICON_DEST="/usr/share/icons/hicolor/scalable/apps"

# Colors (disabled when stdout is not a TTY)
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

info() { printf "${C_PURPLE}[INFO]${C_RESET} %s\n" "$1"; }
ok()   { printf "  ${C_GREEN}[OK]${C_RESET}      %s\n" "$1"; }
warn() { printf "  ${C_YELLOW}[WARN]${C_RESET}    %s\n" "$1"; }
die()  { printf "\n${C_RED}[ERROR]${C_RESET} %s\n" "$1" >&2; exit 1; }

printf "${C_BOLD}${C_PURPLE}%s — Build & Install${C_RESET}\n" "$APP_NAME"
printf "============================================================\n\n"

# ------------------------------------------------------------------------------
# Step 1: Verify required build tools and libraries
# ------------------------------------------------------------------------------
info "Step 1/4: Checking required build tools and libraries..."

MISSING=0
check_cmd() {
    local cmd="$1"
    local label="$2"
    if command -v "$cmd" >/dev/null 2>&1; then
        ok "$label ($(command -v "$cmd"))"
    else
        printf "  ${C_RED}[MISSING]${C_RESET} %s (command '%s' not found)\n" "$label" "$cmd"
        MISSING=$((MISSING + 1))
    fi
}

check_pkg() {
    local pkg="$1"
    local label="$2"
    if pkg-config --exists "$pkg" 2>/dev/null; then
        ok "$label (v$(pkg-config --modversion "$pkg" 2>/dev/null || echo "installed"))"
    else
        printf "  ${C_RED}[MISSING]${C_RESET} %s (pkg-config module '%s' not found)\n" "$label" "$pkg"
        MISSING=$((MISSING + 1))
    fi
}

# C++ compiler
if command -v g++ >/dev/null 2>&1; then
    ok "C++ compiler (g++ $(g++ -dumpfullversion -dumpversion 2>/dev/null || true))"
elif command -v clang++ >/dev/null 2>&1; then
    ok "C++ compiler (clang++ $(command -v clang++))"
else
    printf "  ${C_RED}[MISSING]${C_RESET} C++ compiler (g++ or clang++)\n"
    MISSING=$((MISSING + 1))
fi

# Core build tools
check_cmd "cmake" "CMake"
check_cmd "pkg-config" "pkg-config"

if command -v ninja >/dev/null 2>&1; then
    GENERATOR="Ninja"
    ok "Build tool (ninja)"
elif command -v make >/dev/null 2>&1; then
    GENERATOR="Unix Makefiles"
    ok "Build tool (make)"
else
    printf "  ${C_RED}[MISSING]${C_RESET} Build tool (make or ninja)\n"
    MISSING=$((MISSING + 1))
fi

# Required development libraries
if command -v pkg-config >/dev/null 2>&1; then
    check_pkg "Qt6Core"       "Qt6 Core"
    check_pkg "Qt6Gui"        "Qt6 Gui"
    check_pkg "Qt6Widgets"    "Qt6 Widgets"
    check_pkg "Qt6Multimedia" "Qt6 Multimedia"
    check_pkg "Qt6Network"    "Qt6 Network"
    check_pkg "Qt6DBus"       "Qt6 DBus"
    check_pkg "Qt6Concurrent" "Qt6 Concurrent"
    check_pkg "taglib"        "TagLib"
    check_pkg "libavformat"   "FFmpeg libavformat"
    check_pkg "libavcodec"    "FFmpeg libavcodec"
    check_pkg "libavutil"     "FFmpeg libavutil"
    check_pkg "libswresample" "FFmpeg libswresample"
fi

# Optional runtime/feature backends (warning only, does not abort build)
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists rubberband 2>/dev/null; then
    ok "Optional: Rubber Band (v$(pkg-config --modversion rubberband 2>/dev/null || echo "installed"))"
else
    warn "Optional: librubberband not found (Mashup pitch shifting will use varispeed fallback)"
fi
if command -v yt-dlp >/dev/null 2>&1; then
    ok "Optional: yt-dlp ($(command -v yt-dlp))"
else
    warn "Optional: yt-dlp not found (only needed for Music Downloader)"
fi
if command -v ffmpeg >/dev/null 2>&1; then
    ok "Optional: ffmpeg ($(command -v ffmpeg))"
else
    warn "Optional: ffmpeg not found (only needed for Music Downloader & Cutter)"
fi

if [[ "$MISSING" -gt 0 ]]; then
    cat <<'EOF'

Install missing dependencies first:
  Debian / Ubuntu:
    sudo apt install build-essential cmake ninja-build pkg-config \
      qt6-base-dev qt6-multimedia-dev libtag1-dev \
      libavformat-dev libavcodec-dev libavutil-dev libswresample-dev

  Arch Linux:
    sudo pacman -S base-devel cmake ninja pkgconf qt6-base qt6-multimedia taglib ffmpeg
EOF
    die "Aborting: ${MISSING} required dependenc(ies) missing."
fi

# ------------------------------------------------------------------------------
# Step 2: Configure & Build with CMake
# ------------------------------------------------------------------------------
printf "\n"
info "Step 2/4: Configuring and building ${BIN_NAME}..."

if [[ ! -f "${PROJECT_DIR}/CMakeLists.txt" ]]; then
    die "CMakeLists.txt not found in ${PROJECT_DIR}."
fi

JOBS="$(command -v nproc >/dev/null 2>&1 && nproc || echo 2)"

cmake -S "$PROJECT_DIR" -B "$BUILD_DIR" \
    -G "$GENERATOR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX"

cmake --build "$BUILD_DIR" -j"$JOBS"

if [[ ! -x "${BUILD_DIR}/${BIN_NAME}" ]]; then
    die "Build finished, but executable '${BUILD_DIR}/${BIN_NAME}' was not found."
fi

ok "Build succeeded: ${BUILD_DIR}/${BIN_NAME}"

# ------------------------------------------------------------------------------
# Step 3: Install binary, .desktop entry, and SVG icon
# ------------------------------------------------------------------------------
printf "\n"
info "Step 3/4: Installing files system-wide (sudo may ask for your password)..."

SUDO=""
if [[ "$EUID" -ne 0 ]]; then
    command -v sudo >/dev/null 2>&1 || die "Root privileges required, and 'sudo' is not installed."
    SUDO="sudo"
fi

# 3a. Binary
$SUDO install -Dm755 "${BUILD_DIR}/${BIN_NAME}" "${BIN_DEST}/${BIN_NAME}"
ok "Installed binary   -> ${BIN_DEST}/${BIN_NAME}"

# 3b. Desktop entry
if [[ -f "${PROJECT_DIR}/${DESKTOP_FILE}" ]]; then
    $SUDO install -Dm644 "${PROJECT_DIR}/${DESKTOP_FILE}" "${DESKTOP_DEST}/${DESKTOP_FILE}"
    ok "Installed desktop  -> ${DESKTOP_DEST}/${DESKTOP_FILE}"
else
    warn "Skipping desktop entry: ${DESKTOP_FILE} not found."
fi

# 3c. Scalable SVG icon
if [[ -f "${PROJECT_DIR}/${ICON_FILE}" ]]; then
    $SUDO install -Dm644 "${PROJECT_DIR}/${ICON_FILE}" "${ICON_DEST}/${ICON_FILE}"
    ok "Installed SVG icon -> ${ICON_DEST}/${ICON_FILE}"
else
    warn "Skipping icon: ${ICON_FILE} not found."
fi

# ------------------------------------------------------------------------------
# Step 4: Refresh desktop and icon caches
# ------------------------------------------------------------------------------
printf "\n"
info "Step 4/4: Updating desktop database and icon cache..."

if command -v update-desktop-database >/dev/null 2>&1; then
    $SUDO update-desktop-database -q "$DESKTOP_DEST" || true
    ok "Updated desktop database"
fi

if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    $SUDO gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
    ok "Updated hicolor icon cache"
fi

printf "\n============================================================\n"
printf "${C_GREEN}${C_BOLD}Done! %s has been installed successfully.${C_RESET}\n" "$APP_NAME"
printf "Run it from your terminal with: ${C_BOLD}%s${C_RESET}\n" "$BIN_NAME"
printf "Or launch it from your desktop application menu.\n"
