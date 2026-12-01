#!/bin/sh

set -eu

bin_dir="$RUNNER_TEMP/sccache-bin"
if [ "${1:-}" = --enable ]; then
    # Start only after the disk cache has been restored. If startup fails,
    # leave the binary off PATH so CMake can build without it.
    "$bin_dir/sccache" --start-server
    # Keep paths embedded in cached objects independent of the checkout root.
    path_map="\"-ffile-prefix-map=$GITHUB_WORKSPACE=.\""
    printf 'CFLAGS=%s\nCXXFLAGS=%s\n' \
        "${CFLAGS:+$CFLAGS }$path_map" "${CXXFLAGS:+$CXXFLAGS }$path_map" >> "$GITHUB_ENV"
    printf '%s\n' "$bin_dir" >> "$GITHUB_PATH"
    exit 0
fi

case "$RUNNER_ARCH" in
    X86) arch=i686 ;;
    X64) arch=x86_64 ;;
    ARM) arch=armv7 ;;
    ARM64) arch=aarch64 ;;
    *) echo "Unsupported sccache architecture: $RUNNER_ARCH" >&2; exit 1 ;;
esac

case "$RUNNER_OS/$RUNNER_ARCH" in
    Linux/ARM) platform=unknown-linux-musleabi ;;
    Linux/*) platform=unknown-linux-musl ;;
    macOS/*) platform=apple-darwin ;;
    *) echo "Unsupported sccache platform: $RUNNER_OS" >&2; exit 1 ;;
esac

archive="sccache-v${SCCACHE_VERSION:?}-$arch-$platform"
url="https://github.com/mozilla/sccache/releases/download/v$SCCACHE_VERSION/$archive.tar.gz"
tmp=$(mktemp -d "$RUNNER_TEMP/sccache.XXXXXX")
trap 'rm -rf -- "$tmp"' EXIT

echo "Downloading $url"
curl --fail --silent --show-error --location \
    --retry 2 --retry-all-errors --retry-max-time 30 \
    --connect-timeout 5 --max-time 20 \
    --output "$tmp/$archive.tar.gz" "$url"
tar -xzf "$tmp/$archive.tar.gz" -C "$tmp" "$archive/sccache"

mkdir -p "$bin_dir" "$HOME/.sccache"
install -m 755 "$tmp/$archive/sccache" "$bin_dir/sccache"
"$bin_dir/sccache" --version

printf 'SCCACHE_DIR=%s\nSCCACHE_BASEDIRS=%s\n' \
    "$HOME/.sccache" "$GITHUB_WORKSPACE" >> "$GITHUB_ENV"
if [ "${RUNNER_DEBUG:-}" = 1 ]; then
    echo "SCCACHE_RECACHE=true" >> "$GITHUB_ENV"
    echo "Ignoring cached compilation artifacts in debug mode"
fi
