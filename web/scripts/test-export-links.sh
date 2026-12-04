#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
set -eu

site=$(mktemp -d)
trap 'rm -rf "$site"' EXIT
mkdir -p "$site/guides" "$site/reference"
printf '<h1 id="home">Conky</h1>\n' > "$site/index.html"
printf '<h1 id="conky_surface()">Lua</h1><h2 id="café">Unicode</h2>\n' > "$site/lua.html"
printf '<h1 id="api">Reference</h1>\n' > "$site/reference/index.html"

# An unlinked page still needs checking. External hosts stay offline.
page=$site/guides/start.html
cat > "$page" <<'HTML'
<a href="../lua#conky_surface%28%29">Relative</a>
<a href="/lua/#caf%C3%A9">Clean route with trailing slash</a>
<a href="https://conky.cc/reference/#api">Directory index</a>
<a href="//conky.cc/#home">Home</a>
<a href="https://external.invalid/missing">External</a>
<a href="//external.invalid/missing">External, protocol-relative</a>
HTML
bun run check:export-links "$site"

# Each broken link must independently produce lychee's link-error exit code.
for href in '../missing' '/reference/#absent' '/lua/#th%C3%A9' \
  'https://conky.cc/lua#removed%28%29' '//conky.cc/missing'; do
  printf '<a href="%s">Broken</a>\n' "$href" > "$page"
  status=0
  bun run check:export-links "$site" || status=$?
  if [ "$status" != 2 ]; then
    echo "Expected a broken link for $href, got exit $status" >&2
    exit 1
  fi
done
