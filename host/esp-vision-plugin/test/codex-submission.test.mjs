// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { mkdtemp, rm } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { resolve } from 'node:path'
import { test } from 'node:test'
import { buildCodexSubmission } from '../scripts/codex-submission.mjs'

test('Codex submission keeps the portable package and rejects incomplete final exports', async t => {
  const directory = await mkdtemp(resolve(tmpdir(), 'codex-submission-'))
  t.after(() => rm(directory, { recursive: true, force: true }))
  const metadata = {
    release_notes: 'Submission fixture',
    test_cases: {
      positive: Array.from({ length: 5 }, (_, index) => ({
        description: `Positive ${index}`, prompt: `Example ${index}`,
        tools_triggered: 'get_api', expected_behavior: 'Returns an API entry',
      })),
      negative: Array.from({ length: 3 }, (_, index) => ({
        description: `Negative ${index}`, prompt: `Boundary ${index}`,
      })),
    },
  }
  const options = { outputDirectory: directory, version: '0.2.1', metadata }
  await assert.rejects(buildCodexSubmission(options), /demo_recording_url requires/)

  const draft = await buildCodexSubmission({ ...options, draft: true })
  const archived = archiveDetails(draft.archivePath)
  assert.match(draft.archivePath, /internal-draft\.zip$/)
  assert.equal(archived.plugin.name, 'esp-vision')
  assert.equal(archived.plugin.version, options.version)
  assert.deepEqual(Object.keys(archived.mcp.mcpServers), ['esp-vision-knowledge'])
  for (const path of ['skills/esp-vision-development/SKILL.md',
    'skills/esp-vision-development/references/application-workflow.md', 'cli/device-cli.mjs']) {
    assert.ok(archived.names.includes(path), path)
  }
  assert.ok(archived.names.every(name => !name.startsWith('.') && !name.includes('node_modules/')))
  const openai = archived.plugin.extensions['com.openai']
  assert.equal(openai.requires_local_executor, true)
  assert.equal(openai.interface.supportURL, 'https://github.com/espressif/esp-vision/issues')
  assert.equal(openai.interface.privacyPolicyURL, 'https://www.espressif.com/en/content/privacy')
  assert.equal(openai.interface.termsOfServiceURL, 'https://www.espressif.com/en/content/terms-use')
  assert.deepEqual(openai.review.test_cases, metadata.test_cases)
  assert.equal(openai.review.demo_recording_url, undefined)

  const legal = { ...metadata, privacyPolicyURL: 'https://example.com/privacy', termsOfServiceURL: 'https://example.com/terms' }
  await assert.rejects(buildCodexSubmission({ ...options, metadata: { ...legal, privacyPolicyURL: 'http://example.com/' } }), /privacyPolicyURL requires/)
  const full = await buildCodexSubmission({ ...options, metadata: { ...legal, demo_recording_url: 'https://example.com/demo' } })
  const finalMetadata = archiveDetails(full.archivePath).plugin.extensions['com.openai']
  assert.equal(finalMetadata.interface.privacyPolicyURL, legal.privacyPolicyURL)
  assert.equal(finalMetadata.interface.termsOfServiceURL, legal.termsOfServiceURL)
  assert.equal(finalMetadata.review.demo_recording_url, 'https://example.com/demo')
  assert.equal(finalMetadata.publication.release_notes, metadata.release_notes)
})

function archiveDetails(path) {
  return JSON.parse(execFileSync('python3', ['-c', [
    'import json, sys, zipfile',
    'with zipfile.ZipFile(sys.argv[1]) as archive:',
    '    assert archive.testzip() is None',
    '    print(json.dumps(dict(names=archive.namelist(), plugin=json.loads(archive.read("plugin.json")), mcp=json.loads(archive.read("mcp.json")))))',
  ].join('\n'), path], { encoding: 'utf8' }))
}
