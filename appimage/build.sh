#!/bin/bash

set -e
set -x

MODE=Release
if [ "$1" == "--debug" ]; then
    MODE=Debug
    export NO_STRIP=1 # disable strip in linuxdeploy
fi

# CI keeps generated headers and debug paths under the sccache workspace root.
# Local builds use a temporary directory, on a RAM disk if available.
if [ -n "${APPIMAGE_BUILD_DIR:-}" ]; then
    BUILD_DIR=$APPIMAGE_BUILD_DIR
    mkdir -- "$BUILD_DIR"
else
    if [ -z "$CI" ] && [ -d /dev/shm ]; then
        TEMP_BASE=/dev/shm
    else
        TEMP_BASE=/tmp
    fi
    BUILD_DIR=$(mktemp -d -p "$TEMP_BASE" AppImageLauncher-build-XXXXXX)
fi

# make sure to clean up build dir, even if errors occur
cleanup () {
    if [ -d "$BUILD_DIR" ]; then
        rm -rf "$BUILD_DIR"
    fi
}
trap cleanup EXIT

# store repo root as variable
REPO_ROOT=$(readlink -f "$(dirname "$(dirname "$0")")")
OLD_CWD=$(readlink -f .)

# check if we have a recent enough version of librsvg
if pkg-config --atleast-version 2.60 librsvg-2.0; then
  ENABLE_RSVG=ON
else
  ENABLE_RSVG=OFF
fi

# switch to build dir
pushd "$BUILD_DIR"

# configure build files with cmake
# we need to explicitly set the install prefix, as CMake's default is /usr/local for some reason...
cmake -G Ninja                         \
  -DCMAKE_BUILD_TYPE=$MODE             \
  -DRELEASE="$RELEASE"                 \
  -DBUILD_AUDACIOUS=ON                 \
  -DBUILD_DOCS=ON                      \
  -DBUILD_HTTP=ON                      \
  -DBUILD_ICAL=ON                      \
  -DBUILD_ICONV=ON                     \
  -DBUILD_IRC=ON                       \
  -DBUILD_JOURNAL=ON                   \
  -DBUILD_LUA_CAIRO=ON                 \
  -DBUILD_LUA_IMLIB2=ON                \
  -DBUILD_LUA_RSVG=${ENABLE_RSVG}      \
  -DBUILD_LUA_TEXT=ON                  \
  -DBUILD_MYSQL=ON                     \
  -DBUILD_NVIDIA=ON                    \
  -DBUILD_PULSEAUDIO=ON                \
  -DBUILD_RSS=ON                       \
  -DBUILD_CURL=ON                      \
  -DBUILD_WAYLAND=ON                   \
  -DBUILD_WLAN=ON                      \
  -DBUILD_X11=ON                       \
  -DBUILD_XMMS2=ON                     \
  -DCMAKE_INSTALL_PREFIX=./AppDir/usr  \
  "$REPO_ROOT"

# build project and install files into AppDir
cmake --build .
cmake --install .

download_asset() {
    curl --fail --silent --show-error --location \
        --retry 2 --retry-all-errors --retry-max-time 30 \
        --connect-timeout 5 --max-time 45 \
        --output "$2" "https://github.com/$1/releases/download/continuous/$2"
}

# linuxdeploy/appimagetool publish per-arch AppImages; the tool names follow
# uname -m (x86_64/aarch64), matching the runner architecture.
TOOL_ARCH=$(uname -m)
CONKY_VERSION=$(AppDir/usr/bin/conky --short-version)
HOMEPAGE=https://github.com/brndnmtthws/conky
cat >> AppDir/usr/share/applications/conky.desktop <<EOF
X-AppImage-Homepage=$HOMEPAGE
X-AppImage-Name=Conky
X-AppImage-Arch=$TOOL_ARCH
X-AppImage-UpdateURL=$HOMEPAGE
EOF

LINUXDEPLOY="linuxdeploy-${TOOL_ARCH}.AppImage"
download_asset linuxdeploy/linuxdeploy "$LINUXDEPLOY"

# make them executable
chmod +x "${LINUXDEPLOY}"

./"${LINUXDEPLOY}" \
  --appdir AppDir \
  -e AppDir/usr/bin/conky \
  -i AppDir/usr/share/icons/hicolor/scalable/apps/conky-logomark-violet.svg \
  -d AppDir/usr/share/applications/conky.desktop

# linuxdeploy creates an AppRun symlink. Replace it without following the link.
rm AppDir/AppRun
install -m 755 "$REPO_ROOT/appimage/AppRun" AppDir/AppRun

# appimagetool requires a PNG or XPM for .DirIcon, rather than an SVG.
cp "$REPO_ROOT/data/logo/conky-logomark-violet.png" AppDir/conky-logomark-violet.png

APPIMAGETOOL="appimagetool-${TOOL_ARCH}.AppImage"
download_asset AppImage/appimagetool "$APPIMAGETOOL"

chmod +x "${APPIMAGETOOL}"

# Download the runtime ourselves so transient HTTP failures get retried too.
RUNTIME="runtime-${TOOL_ARCH}"
download_asset AppImage/type2-runtime "$RUNTIME"

# The oldest glibc release is the canonical download for the AppImage catalog.
# Pin every other variant to its OS and mode when looking for updates.
APPIMAGE_OS=${APPIMAGE_OS:-ubuntu-22.04}
if [[ $APPIMAGE_OS == ubuntu-22.04 && $MODE == Release ]]; then
    ASSET_PATTERN="conky-${TOOL_ARCH}-v*.AppImage"
else
    ASSET_PATTERN="conky-${APPIMAGE_OS}-${TOOL_ARCH}-v*-${MODE,,}.AppImage"
fi
ASSET=${ASSET_PATTERN/\*/$CONKY_VERSION}
UPDATE_INFO="gh-releases-zsync|brndnmtthws|conky|latest|${ASSET_PATTERN}.zsync"
appimagetool_args=(--runtime-file "$RUNTIME" --updateinformation "$UPDATE_INFO")

GPG_KEY=C793F1BA
if gpg --list-keys ${GPG_KEY}; then
    appimagetool_args+=(--sign --sign-key "$GPG_KEY")
fi
# VERSION sets X-AppImage-Version. Use the final filename so zsyncmake
# records the correct download URL after appimagetool signs the image.
VERSION="$CONKY_VERSION" ./"$APPIMAGETOOL" "${appimagetool_args[@]}" AppDir "$ASSET"

mv "$ASSET" "$ASSET.zsync" "$OLD_CWD"
if [[ -n ${GITHUB_OUTPUT:-} ]]; then
    echo "asset=$ASSET" >> "$GITHUB_OUTPUT"
fi

# gzip & copy the man page, which will be attached to releases
gzip doc/conky.1
mv doc/conky.1.gz "$OLD_CWD"
