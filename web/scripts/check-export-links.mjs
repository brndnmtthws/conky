// SPDX-License-Identifier: GPL-3.0-only
import { spawnSync } from 'node:child_process'
import { statSync } from 'node:fs'
import { join, resolve } from 'node:path'
import { fileURLToPath, pathToFileURL } from 'node:url'

const root = resolve(process.argv[2] ?? 'out')
if (!statSync(join(root, 'index.html'), { throwIfNoEntry: false })?.isFile()) {
  throw new Error(`Missing ${join(root, 'index.html')}. Build the website first.`)
}

// In local HTML lychee resolves //conky.cc links to file://conky.cc.
// Escape dollar signs in the replacement URL for lychee's regex remapper.
const localURL = pathToFileURL(root).href.replaceAll('$', '%24')
const config = fileURLToPath(new URL('../lychee.toml', import.meta.url))
const { status, error } = spawnSync('lychee', [
  '--config', config,
  '--root-dir', root,
  '--remap', `^(?:https?|file)://conky\\.cc/ ${localURL}/`,
  '--', root,
], { stdio: 'inherit' })
if (error) throw error
process.exitCode = status ?? 1
