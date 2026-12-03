// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import assert from 'node:assert/strict'
import { createHash } from 'node:crypto'
import test from 'node:test'
import { evReplExecInputBytes } from '../src/evrepl.js'
import { parseArgs } from './hardware-check.mjs'
import { runUsjCheck } from './usj-checks.mjs'

const nonce = '0123456789abcdef'
const options = { serial: '/dev/ttyACM3', role: 'usj' }
const port = { address: options.serial, interface: 'usj', usb: { vendorId: 0x303a, productId: 0x1001 } }
const usjSink = { id: 'usj', kind: 'usb_serial_jtag', supported: true, state: 'active', present: null, connected: null, owner: true }
const usbSink = { id: 'usb', kind: 'usb_otg_cdc', supported: true, owner: true }

function setup({ mutate = output => output, ports = [port], drop = false, reboot = false, sinks = () => [usjSink] } = {}) {
  let connected = true, cycle = 0, epoch = 1, executed = 0, preserved, cleaned = false
  const variable = '_evusj_' + nonce
  const stream = marker => Array.from({ length: 64 }, (_value, index) =>
    [marker, index, '0123456789abcdef'.repeat(4)].join(':')).join('\n')
  const device = {
    async inspect() {
      if (!connected) throw Object.assign(new Error('Disconnected'), { code: 'DEVICE_NOT_READY' })
      return {
        identity: { board: 'ESP32_P4X_EYE', deviceId: 'fixture', firmwareVersion: 'test' },
        capabilities: { limits: { replInputMax: 511 }, sinks: sinks(cycle) },
        runtime: { role: 'usj', vmReady: true, vmEpoch: epoch, parser: { droppedFrames: drop ? executed : 0, incompleteFrameTimeouts: 0 } },
      }
    },
    async disconnect() { assert.ok(connected); connected = false },
    async connect({ role }) {
      assert.equal(role, 'usj')
      assert.ok(!connected)
      connected = true
      cycle++
      if (reboot) preserved = undefined
    },
    python: { async execute({ source }) {
      assert.ok(connected)
      assert.ok(evReplExecInputBytes(source) <= 511)
      executed++
      let output
      if (source.startsWith(variable + '=')) {
        preserved = 'EV_USJ_KEEP_' + nonce
        output = preserved
      } else if (source.startsWith('globals().pop(')) {
        cleaned = true
        preserved = undefined
        output = 'EV_USJ_CLEAN'
      } else if (source.startsWith('print(' + variable + '+')) {
        output = preserved ? preserved + ':' + (cycle - 1) : 'NameError'
      } else if (source.startsWith('exec(')) {
        output = stream(source.match(/'(EV_USJ_[A-Za-z0-9_]+):'/)[1])
      } else {
        const marker = source.match(/"([^"]+):"/)[1]
        const payload = source.match(/sha256\(b'([^']+)'\)/)[1]
        output = marker + ':' + createHash('sha256').update(payload).digest('hex')
      }
      return { ok: true, output: mutate(output + '\n', source), outputTruncated: false }
    } },
  }
  return {
    run: (name, request = options) => runUsjCheck(name, device, request, {
      nonce, discover: async ({ probe }) => {
        assert.equal(probe, false)
        return { devices: ports, warnings: [], sourcesAvailable: 1 }
      },
    }),
    counts: () => ({ executed, cycle, cleaned }),
  }
}

test('USJ target checks require explicit selection on the serial CLI', () => {
  for (const transport of [['--tcp', 'localhost'], ['--serial', '/dev/ttyACM3', '--role', 'uart']]) {
    assert.throws(() => parseArgs([...transport, '--checks', 'usj_burst']), { code: 'ARGUMENT' })
  }
  assert.ok(!parseArgs(['--serial', '/dev/ttyACM3', '--checks', 'all']).checks.includes('usj_burst'))
  assert.deepEqual(parseArgs(['--serial', '/dev/ttyACM3', '--role', 'usj', '--checks', 'usj_burst,usj_reconnect', '--require-all']).checks,
    ['usj_burst', 'usj_reconnect'])
})

test('near-limit USJ check alternates short, full input, and streamed output', async () => {
  const rig = setup()
  const result = await rig.run('usj_burst')
  assert.equal(rig.counts().executed, 100)
  assert.equal(result.firmwareOwner, 'usj')
  assert.equal(result.rounds, 100)
  assert.equal(result.short + result.nearLimit + result.stream, 100)
  assert.equal(result.largestInput, 511)
  assert.ok(result.outputBytes > 100000)
  assert.match(result.transcriptSha256, /^[a-f0-9]{64}$/)
})

test('USJ burst rejects a duplicate reply and dropped-frame diagnostics', async () => {
  await assert.rejects(setup({ mutate: content => content + content }).run('usj_burst'), { code: 'USJ_ROUNDTRIP_MISMATCH' })
  await assert.rejects(setup({ drop: true }).run('usj_burst'), { code: 'USJ_PARSER_ERRORS' })
})

test('USJ check rejects USB-OTG even if the requested role is usj', async () => {
  const rig = setup({ ports: [{ ...port, interface: 'usb', usb: { ...port.usb, productId: 0x4003 } }] })
  await assert.rejects(rig.run('usj_burst'), { code: 'USJ_ENDPOINT_MISMATCH' })
  assert.equal(rig.counts().executed, 0)
})

test('USJ check rejects a matching USB descriptor when firmware reports USB-OTG ownership', async () => {
  const rig = setup({ sinks: () => [{ ...usjSink, owner: false }, usbSink] })
  await assert.rejects(rig.run('usj_burst'), { code: 'USJ_OWNER_MISMATCH' })
  assert.equal(rig.counts().executed, 0)
})

test('USJ check requires an unambiguous firmware owner', async () => {
  for (const advertised of [undefined, [{ ...usjSink, owner: false }], [usjSink, usbSink]]) {
    const rig = setup({ sinks: () => advertised })
    await assert.rejects(rig.run('usj_burst'), { code: 'USJ_OWNER_MISMATCH' })
    assert.equal(rig.counts().executed, 0)
  }
})

test('USJ reconnect requires ten live handoffs and cleans its own sentinel', async () => {
  const rig = setup()
  const result = await rig.run('usj_reconnect')
  assert.equal(result.cycles, 10)
  assert.equal(result.firmwareOwner, 'usj')
  assert.deepEqual(rig.counts(), { executed: 22, cycle: 10, cleaned: true })
})

test('USJ reconnect rejects changed firmware ownership and cleans its sentinel on the same VM', async () => {
  const rig = setup({ sinks: cycle => cycle ? [usbSink] : [usjSink] })
  await assert.rejects(rig.run('usj_reconnect'), { code: 'USJ_OWNER_MISMATCH' })
  assert.deepEqual(rig.counts(), { executed: 3, cycle: 1, cleaned: true })
})

test('USJ reconnect detects hard-restart state loss even with an unchanged epoch', async () => {
  const rig = setup({ reboot: true })
  await assert.rejects(rig.run('usj_reconnect'), { code: 'USJ_ROUNDTRIP_MISMATCH' })
  assert.deepEqual(rig.counts(), { executed: 4, cycle: 1, cleaned: true })
})
