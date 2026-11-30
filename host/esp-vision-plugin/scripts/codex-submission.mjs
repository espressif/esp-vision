// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import assert from 'node:assert/strict'
import { readFile } from 'node:fs/promises'
import { dirname, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { parseArgs } from 'node:util'
import { createExport, json } from './export-common.mjs'

const packageRoot = resolve(dirname(fileURLToPath(import.meta.url)), '..')

function httpsUrl(value, field) {
  assert.ok(typeof value === 'string' && value.startsWith('https://') && value.length <= 1024 && URL.canParse(value), `${field} requires a public HTTPS URL`)
  const url = new URL(value)
  assert.ok(url.protocol === 'https:' && !url.username && !url.password && value === value.trim(), `${field} requires a public HTTPS URL`)
  return value
}

function reviewCases(cases, count, fields) {
  assert.ok(Array.isArray(cases) && cases.length === count, `Expected ${count} review cases with ${fields.join(', ')}`)
  return cases.map(reviewCase => Object.fromEntries(fields.map(field => {
    const value = reviewCase?.[field]
    assert.ok(typeof value === 'string' && value.trim() && value.length <= 4000, `Review case requires ${field} of at most 4000 characters`)
    return [field, value]
  })))
}

export async function buildCodexSubmission({ sourceRoot = packageRoot, outputDirectory, version, metadata, draft = false }) {
  assert.match(version ?? '', /^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$/)
  const bundle = await createExport({ sourceRoot, packageRoot, outputDirectory })
  const { source, original, add } = bundle
  const openai = original.extensions['com.openai']
  const listing = { ...openai.interface }
  for (const field of ['websiteURL', 'supportURL']) httpsUrl(listing[field], field)
  for (const field of ['privacyPolicyURL', 'termsOfServiceURL']) {
    const value = metadata[field] ?? listing[field]
    if (!draft || value !== undefined) listing[field] = httpsUrl(value, field)
  }

  const review = {
    test_cases: {
      positive: reviewCases(metadata.test_cases?.positive, 5, ['description', 'prompt', 'tools_triggered', 'expected_behavior']),
      negative: reviewCases(metadata.test_cases?.negative, 3, ['description', 'prompt']),
    },
  }
  if (!draft || metadata.demo_recording_url !== undefined) {
    review.demo_recording_url = httpsUrl(metadata.demo_recording_url, 'demo_recording_url')
  }
  assert.ok(typeof metadata.release_notes === 'string' && metadata.release_notes.trim(), 'release_notes are required')

  const { $schema, name, description, author, homepage, repository, license, keywords } = original
  add('plugin.json', json({
    $schema, name, version, description, author, homepage, repository, license, keywords,
    extensions: { 'com.openai': {
      requires_local_executor: openai.requires_local_executor,
      interface: listing,
      review,
      publication: { release_notes: metadata.release_notes },
    } },
  }))
  add('mcp.json', await readFile(resolve(source, 'mcp.json')))
  for (const { path } of bundle.info.files) {
    if (path.startsWith('skills/') && !bundle.files.has(path)) add(path, await readFile(resolve(source, path)))
  }

  const suffix = draft ? '-internal-draft' : ''
  return bundle.finish(`${name}-codex-${version}${suffix}.zip`)
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const { values } = parseArgs({ options: {
    source: { type: 'string' },
    'output-dir': { type: 'string' },
    version: { type: 'string' },
    metadata: { type: 'string' },
    draft: { type: 'boolean' },
  } })
  assert.ok(values.metadata, 'Pass --metadata with the public review information JSON')
  const result = await buildCodexSubmission({
    sourceRoot: values.source, outputDirectory: values['output-dir'], version: values.version,
    metadata: JSON.parse(await readFile(values.metadata, 'utf8')), draft: values.draft,
  })
  process.stdout.write(json(result))
}
