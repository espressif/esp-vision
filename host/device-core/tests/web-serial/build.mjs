// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0

// From the Device Core source directory after installing dev dependencies:
// node tests/web-serial/build.mjs <output.html> [build-label]
import { readFile, writeFile } from 'node:fs/promises'
import { fileURLToPath } from 'node:url'
import { build } from 'esbuild'

const [, , output, label = 'local'] = process.argv
if (!output || !output.endsWith('.html')) throw new Error('Provide an output .html path')
const template = await readFile(new URL('index.html', import.meta.url), 'utf8')
const result = await build({
  entryPoints: [fileURLToPath(new URL('continuity.js', import.meta.url))],
  bundle: true, write: false, minify: true, platform: 'browser',
  define: { BUILD_LABEL: JSON.stringify(label) },
})
const script = result.outputFiles[0].text
if (/<\/script/i.test(script)) throw new Error('Unsafe inline script terminator')
await writeFile(output, template.replace('<!-- bundle -->', () => '<script>' + script + '</script>'), { flag: 'wx' })
