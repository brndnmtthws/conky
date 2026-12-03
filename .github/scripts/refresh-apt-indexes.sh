#!/bin/sh

set -eu

refresh() {
    sudo timeout --kill-after=5s "$1" apt-get -q -o Acquire::Languages=none --error-on=any update
}

if refresh 60s; then
    exit 0
fi

# APT can return to a stalled cloud mirror for package indexes even after
# fetching InRelease from a fallback. Keep the runner's HTTPS fallbacks for
# the retry and the subsequent package install.
echo '::warning::APT index refresh failed; retrying without the runner cloud mirrors'
mirrors=/etc/apt/apt-mirrors.txt
if [ -f "$mirrors" ]; then
    sudo sed -i -E '\@^http://(azure|us-east-2\.ec2)\.archive\.ubuntu\.com/@d' "$mirrors"
fi
refresh 180s
