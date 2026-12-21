// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0

// Record the same serial bytes that Device Core reads during the concurrent
// camera test. Keep the wire capture independent of the SDK's JPEG callbacks.
import { writeFile } from 'node:fs/promises'
import { createDevice } from '../host/device-core/src/index.js'
import { serialTransport } from '../host/device-core/src/node.js'

const [serial, output, source] = process.argv.slice(2)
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
  await device.connect({ timeout: 8000 })
  const result = await device.python.execute({ source, timeout: 25000 })
  console.log(JSON.stringify({ ok: result.ok, result }))
} finally {
  await device.disconnect()
  await writeFile(output, Buffer.concat(chunks))
}
