// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import assert from 'node:assert/strict'
import test from 'node:test'
import { setImmediate as turn } from 'node:timers/promises'
import { createDevice } from '../src/index.js'
import { serialTransport } from '../src/node_transport.js'
import { NodeSerialPort, serialPortInfo, serialFailure } from '../src/node_serial.js'
import { serialFixture } from './serial-fixture.mjs'

test('native Windows and Unix permission errors retain port-specific diagnosis', () => {
  for (const message of ['Opening COM9: Access denied', 'Permission denied, cannot open /dev/ttyACM0']) {
    assert.equal(serialFailure(new Error(message), 'open').code, 'SERIAL_ACCESS_DENIED')
  }
})

test('native runtime transport is passive, exclusive and keeps byte/control ordering', async () => {
  const f = serialFixture(), received = []
  const transport = serialTransport({ serial: 'COM9' }, { binding: f.binding })
  transport.subscribe({ data: bytes => received.push(...bytes) })
  assert.deepEqual(f.events, [])
  await transport.connect()
  assert.equal(f.events[0][1].lock, true)
  assert.equal(f.events[0][1].hupcl, false)
  assert.deepEqual(f.events[1], ['signals', { dtr: false, rts: false }])
  f.push(Uint8Array.of(0, 0xc0, 255)); await turn()
  assert.deepEqual(received, [0, 0xc0, 255])
  const data = Uint8Array.of(4, 5)
  const write = transport.writeBytes(data); data.fill(9)
  await Promise.all([write, transport.drain(), transport.setBaudRate(921600)])
  assert.deepEqual(f.events.slice(2), [['write', [4, 5]], ['drain'], ['baud', { baudRate: 921600 }]])
  assert.equal(transport.getDiagnostics().baudRate, 921600)
  await transport.disconnect()
  assert.equal(f.handle.isOpen, false)
  await assert.rejects(transport.writeBytes(Uint8Array.of(1)), { code: 'SERIAL_CLOSED' })
})

test('runtime UART leaves both modem lines released, including through an in-place retune', async () => {
  const f = serialFixture()
  const transport = serialTransport({ serial: 'COM9', role: 'uart' }, { binding: f.binding })
  await transport.connect()
  try {
    await assert.rejects(transport.setBaudRate(115200, { signal: AbortSignal.abort() }), { name: 'AbortError' })
    await transport.setBaudRate(115200)
    await transport.setBaudRate(2000000)
    await transport.setBaudRate(2000000)
    assert.deepEqual(f.events.slice(1), [['signals', { dtr: false, rts: false }], ['baud', { baudRate: 2000000 }]])
  } finally { await transport.disconnect() }
})

test('runtime opens only the selected path and releases both lines without enumeration', async () => {
  for (const options of [
    { serial: 'COM9' }, { serial: '/dev/ttyUSB0' }, { serial: '/dev/ttyACM0' },
    { serial: 'COM9', role: 'usb', vendorId: 0x303a },
    { serial: 'COM9', role: 'usj', vendorId: 0x303a },
    { serial: 'COM9', role: 'uart', vendorId: 0x10c4 },
    { serial: 'COM9', role: 'serial', vendorId: 0x1234 },
  ]) {
    const f = serialFixture(), binding = await f.binding()
    binding.list = async () => { f.events.push(['list']); return [] }
    const transport = serialTransport(options, { binding: async () => binding })
    assert.deepEqual(f.events, [])
    await transport.connect()
    await transport.disconnect()
    assert.deepEqual(f.events, [
      ['open', { path: options.serial, baudRate: 115200, lock: true, hupcl: false, rtscts: false }],
      ['signals', { dtr: false, rts: false }], ['close'],
    ])
  }
})

test('cancel while loading the serial backend never opens the selected port', async () => {
  const f = serialFixture(), controller = new AbortController(), ready = Promise.withResolvers()
  const transport = serialTransport({ serial: 'COM9' }, { binding: () => ready.promise })
  const connecting = transport.connect({ signal: controller.signal })
  await turn()
  controller.abort()
  await assert.rejects(connecting)
  ready.resolve(await f.binding())
  await turn()
  assert.deepEqual(f.events, [])
})

test('a cancelled late native UART open releases the lines before closing', async () => {
  const f = serialFixture(), controller = new AbortController(), gate = Promise.withResolvers()
  const transport = serialTransport({ serial: 'COM9', role: 'uart' }, { binding: async () => ({ open: () => gate.promise }) })
  const connecting = transport.connect({ signal: controller.signal })
  await turn()
  controller.abort()
  await assert.rejects(connecting)
  gate.resolve(f.handle)
  await turn()
  assert.deepEqual(f.events, [['signals', { dtr: false, rts: false }], ['close']])
})

test('cancelling during native UART release cannot close the descriptor underneath it', async () => {
  const f = serialFixture(), controller = new AbortController(), gate = Promise.withResolvers()
  f.handle.set = async () => { await gate.promise; f.events.push(['released']) }
  const transport = serialTransport({ serial: 'COM9', role: 'uart' }, f)
  const connecting = transport.connect({ signal: controller.signal })
  await turn()
  controller.abort()
  await assert.rejects(connecting)
  gate.resolve()
  await turn()
  assert.deepEqual(f.events.map(([event]) => event), ['open', 'released', 'close'])
})

test('a rejected native UART release preserves the failure and closes before I/O', async () => {
  const f = serialFixture(), cause = new Error('modem control failed')
  f.handle.set = async () => { throw cause }
  const transport = serialTransport({ serial: 'COM9', role: 'uart' }, f)
  await assert.rejects(transport.connect(), { code: 'SERIAL_SIGNALS', cause })
  assert.deepEqual(f.events.map(([event]) => event), ['open', 'close'])
})

test('all runtime roles release both lines before the first handshake', async () => {
  for (const role of ['uart', 'usj', 'usb', 'unknown']) {
    const f = serialFixture(), controller = new AbortController()
    const transport = serialTransport({ serial: 'COM9' }, { binding: f.binding })
    const device = createDevice({ transport })
    const opening = device.connect({ role, signal: controller.signal })
    await turn()
    controller.abort()
    await assert.rejects(opening, { name: 'AbortError' })
    await device.disconnect()
    assert.deepEqual(f.events[1], ['signals', { dtr: false, rts: false }], role)
  }
})

test('Web Serial-shaped npm port preserves the other modem signals and changes baud in place', async () => {
  const f = serialFixture(), port = new NodeSerialPort({ path: 'COM3', vendorId: 0x303a, productId: 0x1001 }, f)
  assert.deepEqual(port.getInfo(), { usbVendorId: 0x303a, usbProductId: 0x1001 })
  await port.open({ baudRate: 115200 })
  assert.deepEqual(f.events[1], ['signals', { dtr: false, rts: false }])
  await port.setSignals({ dataTerminalReady: true })
  await port.setSignals({ requestToSend: true })
  assert.deepEqual(f.events.at(-1), ['signals', { dtr: true, rts: true }])
  await port.setBaudRate(460800)
  assert.equal(f.events.filter(([kind]) => kind === 'open').length, 1)
  const reader = port.readable.getReader()
  const pending = reader.read()
  await reader.cancel()
  assert.equal((await pending).done, true)
  reader.releaseLock()
  assert.equal(port.readable, null)
  assert.equal(f.handle.isOpen, false)
  await port.close()
})

test('late writes and queued bytes from an old connection cannot reach or close a replacement', async () => {
  const first = serialFixture(), second = serialFixture()
  let opens = 0, started, rejectWrite
  const writing = new Promise(resolve => { started = resolve })
  first.handle.write = () => new Promise((_, reject) => { rejectWrite = reject; started() })
  const transport = serialTransport({ serial: 'COM9' }, { binding: () => (++opens === 1 ? first : second).binding() })
  await transport.connect()
  const old = assert.rejects(transport.writeBytes(Uint8Array.of(1)), { code: 'SERIAL_CLOSED' })
  await writing
  const queued = assert.rejects(transport.writeBytes(Uint8Array.of(2)), { code: 'SERIAL_CLOSED' })
  const closing = transport.disconnect()
  await assert.rejects(transport.connect(), { code: 'TRANSPORT_BUSY' })
  await closing; await transport.connect()
  rejectWrite(new Error('old descriptor closed'))
  await old; await queued
  assert.equal(transport.getDiagnostics().connected, true)
  await transport.writeBytes(Uint8Array.of(3))
  assert.deepEqual(second.events.filter(([kind]) => kind === 'write'), [['write', [3]]])
  await transport.disconnect()
})

for (const [code, expected] of [['EACCES', 'SERIAL_ACCESS_DENIED'], ['EPERM', 'SERIAL_ACCESS_DENIED'], ['EBUSY', 'SERIAL_BUSY']]) {
  test(`native open maps ${code} without a Python diagnostic subprocess`, async () => {
    const transport = serialTransport({ serial: 'COM3' }, { binding: async () => ({ open: async () => { throw Object.assign(new Error('private'), { code }) } }) })
    await assert.rejects(transport.connect(), error => error.code === expected && !error.message.includes('private'))
    await transport.disconnect()
  })
}

test('cancel during native open closes a late handle without reading or writing', async () => {
  const f = serialFixture(), controller = new AbortController(), reason = new Error('cancelled')
  let resolveOpen
  const transport = serialTransport({ serial: 'COM9' }, { binding: async () => ({ open: () => new Promise(resolve => { resolveOpen = resolve }) }) })
  const opening = transport.connect({ signal: controller.signal })
  await turn(); controller.abort(reason)
  await assert.rejects(opening)
  resolveOpen(f.handle); await turn()
  assert.equal(f.handle.isOpen, false)
  assert.deepEqual(f.events, [['signals', { dtr: false, rts: false }], ['close']])
})

test('unplug fails pending reader, emits one failure and closes the handle', async () => {
  const f = serialFixture(), events = [], transport = serialTransport({ serial: 'COM9' }, f)
  transport.subscribe({ error: error => events.push(error.code), close: () => events.push('close') })
  await transport.connect()
  f.push(Object.assign(new Error('device removed'), { code: 'EIO' }))
  await turn()
  assert.deepEqual(events, ['SERIAL_ERROR', 'close'])
  assert.equal(transport.getDiagnostics().lastError.stage, 'read')
  await transport.disconnect()
})

test('signal configuration failure closes an acquired native port', async () => {
  const f = serialFixture(); f.handle.set = async () => { throw new Error('unsupported') }
  const port = new NodeSerialPort({ path: 'COM9' }, f)
  await assert.rejects(port.open(), /unsupported/)
  assert.equal(f.handle.isOpen, false)
})

test('Linux enumeration recovers physical USB topology and runtime product without opening', async () => {
  const directory = '/sys/devices/pci/usb1/1-2'
  const descriptors = { idVendor: '303a', idProduct: '4003', serial: '001122334455', product: 'ESP-VISION' }
  const info = await serialPortInfo({ path: '/dev/ttyACM0' }, {
    platform: 'linux', resolvePath: async () => directory + '/1-2:1.0',
    read: async path => { const name = path.slice(directory.length + 1); if (!(name in descriptors)) throw new Error('not here'); return descriptors[name] },
  })
  assert.equal(info.location, '1-2')
  assert.equal(info.productId, 0x4003)
  assert.equal(info.serialNumber, descriptors.serial)
  assert.equal(info.product, 'ESP-VISION')
})
