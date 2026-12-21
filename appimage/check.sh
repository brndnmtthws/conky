#!/bin/bash
set -euo pipefail

asset=$1
arch=$2

"./$asset" --version
version=$("./$asset" --short-version)

# Process managers must show the real Conky PID as "conky", not "AppRun".
config=$(mktemp)
trap 'rm -f "$config"' EXIT
cat > "$config" <<'EOF'
local comm = assert(io.open('/proc/self/comm', 'r'))
local name = comm:read('*l')
comm:close()
assert(name == 'conky', 'expected process name conky, got ' .. tostring(name))
conky.config = { output_backend = 'console' }
conky.text = 'AppImage process name check'
EOF
"./$asset" --check-config -c "$config"

"./$asset" --appimage-extract conky.desktop
grep -Fx "X-AppImage-Version=$version" squashfs-root/conky.desktop
grep -Fx "X-AppImage-Arch=$arch" squashfs-root/conky.desktop

pattern=${asset/"$version"/*}
"./$asset" --appimage-updateinformation |
    grep -Fx "gh-releases-zsync|brndnmtthws|conky|latest|$pattern.zsync"

checksum=$(sha1sum "$asset" | cut -d ' ' -f1)
grep -aFx "URL: $asset" "$asset.zsync"
grep -aFx "SHA-1: $checksum" "$asset.zsync"
