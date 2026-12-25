// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import { createDevice } from '../../src/index.js'
import { serialTransport } from '../../src/browser.js'

const ui = id => document.getElementById(id)
const show = text => { ui('status').textContent = text }
const now = () => Math.round(performance.now() * 10) / 10
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms))
const log = { build: BUILD_LABEL, browser: navigator.userAgent, events: [], results: [] }
const controller = new AbortController()
const { signal } = controller
let step = 0, last

function record(event, fields = {}) {
  log.events.push({ at: now(), step, event, ...fields })
}

function halt(why) {
  if (signal.aborted) return
  log.stop = why
  record('halt', { why })
  show('Stopped · ' + why)
  controller.abort(new Error(why))
}

// Observe the SDK's calls without issuing any control-line operations ourselves.
function observe(port, run) {
  let signalStep = 0
  async function call(name, operation, fields) {
    record(name + '.begin', fields)
    try {
      await operation()
      record(name + '.end')
    } catch (error) {
      record(name + '.error', { name: error.name })
      halt(name + ' failed')
      throw error
    }
  }
  return {
    getInfo: () => port.getInfo(),
    get readable() { return port.readable },
    get writable() { return port.writable },
    addEventListener: (...args) => port.addEventListener(...args),
    removeEventListener: (...args) => port.removeEventListener(...args),
    open(options) {
      signal.throwIfAborted()
      if (run.opens >= (run.autoBaud ? 2 : 1)) {
        halt('Blocked an extra reopen')
        signal.throwIfAborted()
      }
      run.opens++
      run.speed = options.baudRate
      signalStep = 0
      return call('open', () => port.open(options), { speed: run.speed })
    },
    setSignals(lines) {
      const key = ['requestToSend', 'dataTerminalReady'][signalStep++]
      if (!key || lines[key] !== false || Object.keys(lines).length !== 1) {
        halt('Unexpected control-line sequence')
        signal.throwIfAborted()
      }
      return call(key, () => port.setSignals(lines), { value: lines[key] })
    },
    close: () => call('close', () => port.close()),
  }
}

function diagnostic(run, event) {
  if (/^(serial|uart)\./.test(event.event)) {
    record(event.event, { baud: event.baudRate, code: event.code })
    if (event.event === 'uart.baud.failed') halt('First baud candidate failed')
  }
  if (event.event !== 'rpc.response' || !event.metadata) return
  const { ts_ms: uptime, vmEpoch: epoch } = event.metadata
  const owner = event.payload?.session?.owner
  record(event.method, { uptime, epoch, owner })
  if (epoch == null) return
  if (!Number.isFinite(uptime)) return halt('Missing device time')
  const point = { at: now(), uptime, epoch }
  if (event.method === 'hello' && !run.first) {
    run.first = point
    if (owner !== 'uart') return halt('Expected a UART owner')
    // Allow five seconds for boot during the initial 15-second idle period.
    if (!last && uptime < 10000) return halt('Unexpectedly short uptime on initial open')
  }
  if (event.method === 'transport.uart.commit') run.committed = point
  if (event.method === 'session.release') run.release = point
  if (last) {
    // Device timestamps wrap at 32 bits. Allow for host scheduling jitter.
    const elapsed = (uptime - last.uptime) >>> 0
    if (epoch !== last.epoch || Math.abs(elapsed - (point.at - last.at)) > 2500) {
      halt('VM epoch or device uptime changed unexpectedly')
    }
  }
  last = point
}

async function connect(port, autoBaud) {
  const run = { step: ++step, autoBaud, opens: 0 }
  log.results.push(run)
  const mode = autoBaud ? 'Auto' : '115200'
  show('Run ' + step + ' · ' + mode)
  const adapter = serialTransport({ port: observe(port, run) })
  const decoder = new TextDecoder()
  let tail = '', previousOpen
  const subscribe = adapter.subscribe.bind(adapter)
  adapter.subscribe = listener => subscribe({
    ...listener,
    data(bytes) {
      if (previousOpen !== run.opens) {
        tail = ''
        previousOpen = run.opens
      }
      const text = tail + decoder.decode(bytes)
      tail = text.slice(-64)
      const marker = text.match(/DOWNLOAD\(USB\/UART0\)|waiting for download|SPI_FAST_FLASH_BOOT|ESP-ROM:esp32[\w-]+/)
      if (marker) {
        record('rom', { marker: marker[0], speed: run.speed })
        halt('Boot marker detected')
      }
      listener.data(bytes)
    },
  })
  const device = createDevice({ transport: adapter })
  device.on('diagnostic', event => diagnostic(run, event))
  try {
    await device.connect({ role: 'uart', autoBaud, probeRepl: false, timeout: 15000, signal })
    if (!run.first) halt('Missing owner handshake')
    if (autoBaud && (!run.committed || run.speed !== 2000000)) halt('2 Mbps was not confirmed')
    if (!signal.aborted) await sleep(2000)
  } catch (error) {
    record('failure', { code: error.code, name: error.name, cause: error.cause?.name })
    halt(error.code || error.name)
  } finally {
    try { await device.disconnect() } catch (error) { halt(error.code || error.name) }
    if (!run.release) halt('Missing release acknowledgement')
    const row = ui('rows').insertRow()
    for (const field of [step, mode, run.opens, run.first?.uptime, run.first?.epoch, run.committed?.uptime,
      run.release?.uptime, signal.aborted ? 'Stopped' : 'Continuous']) {
      row.insertCell().textContent = field ?? '—'
    }
  }
}

ui('build').textContent = log.build
ui('start').disabled = !navigator.serial
if (navigator.serial) show('Waiting for port selection')
ui('start').onclick = async () => {
  let port
  try {
    port = await navigator.serial.requestPort({ filters: [{ usbVendorId: 0x10c4, usbProductId: 0xea60 }] })
  } catch (error) { show(error.name); return }
  ui('start').disabled = true
  ui('cancel').disabled = false
  log.started = new Date().toISOString()
  record('selected', port.getInfo())
  try {
    for (const autoBaud of [false, false, true, false]) {
      const end = now() + (step ? 10000 : 15000)
      while (!signal.aborted && now() < end) {
        show('Keep power connected · waiting ' + Math.ceil((end - now()) / 1000) + ' s')
        await sleep(200)
      }
      if (signal.aborted) break
      await connect(port, autoBaud)
      if (signal.aborted) break
    }
    if (!signal.aborted) show('Four runs complete. Export the timeline. Final close requires separate observation.')
  } catch (error) { halt(error.name) }
  finally {
    ui('cancel').disabled = true
    ui('save').disabled = false
  }
}
ui('cancel').onclick = () => halt('Cancelled')
ui('save').onclick = () => {
  const link = document.createElement('a')
  link.href = URL.createObjectURL(new Blob([JSON.stringify(log, null, 2)], { type: 'application/json' }))
  link.download = 'esp-vision-uart-' + Date.now() + '.json'
  link.click()
  setTimeout(() => URL.revokeObjectURL(link.href), 3000)
}
