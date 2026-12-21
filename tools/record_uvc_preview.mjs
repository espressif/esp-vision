// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0

// Record the same serial bytes that Device Core reads during the concurrent
// camera test. Keep the wire capture independent of the SDK's JPEG callbacks.
import { writeFile } from 'node:fs/promises'
import { createDevice } from '../host/device-core/src/index.js'
import { serialTransport } from '../host/device-core/src/node.js'
import { measurePreview } from '../host/device-core/tests/preview-rate.mjs'

const [serial, output, source, mode] = process.argv.slice(2)
if (!serial || !output || !source) throw new Error('Expected serial port, recording path and Python source')
const transport = serialTransport({ serial })
const chunks = []
const device = createDevice({
  transport: {
    ...transport,
    subscribe(handlers) {
      return transport.subscribe({
        ...handlers,
        data(bytes) {
          chunks.push(Buffer.from(bytes))
          handlers.data(bytes)
        },
      })
    },
  },
})
try {
  await device.connect({ timeout: 8000, role: mode ? 'usb' : 'unknown' })
  const execute = () => device.python.execute({ source, timeout: 25000 })
  if (mode) {
    const rate = await measurePreview(device, 'usb', async () => {
      const result = await execute()
      const match = /^UVC_LOAD (\d+) 0 (\d+)\s*$/m.exec(result.output)
      if (!result.ok || !match) throw new Error('Missing UVC preview load measurements')
      return { flushed: Number(match[1]), elapsedMs: Number(match[2]) }
    }, undefined, { mode, bound: '1' })
    console.log(JSON.stringify({ ok: true, rate }))
  } else {
    const result = await execute()
    console.log(JSON.stringify({ ok: result.ok, result }))
  }
} finally {
  await device.disconnect()
  await writeFile(output, Buffer.concat(chunks))
}
