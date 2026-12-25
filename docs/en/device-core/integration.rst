Integrating the Device Core npm Package
=======================================

:link_to_translation:`zh_CN:[中文]`

For the SDK overview and complete API index, see :doc:`device-core/index <index>`; application parameters/results/events are in :doc:`device-core/api <api>` and all advanced exports in :doc:`device-core/advanced <advanced>`. This page retains runnable integration examples.

This page targets host developers connecting an IDE, Device CLI, agent workflow or custom host application to a device. ``@esp-vision/device-core`` is the shared UI-independent library. Hosts supply physical byte connections without copying the reference Python client or implementing another protocol stack. Agent device operations use the CLI; Knowledge MCP serves documentation over HTTP. See :doc:`communication/wire-protocol <../communication/wire-protocol>` for framing and :doc:`communication/interfaces <../communication/interfaces>` for physical interfaces.

Source, versions and installation
---------------------------------

Device Core is maintained in ``host/device-core/`` in the ESP-VISION firmware repository. ``host/`` contains code running on the host, not firmware modules. IDEs and custom applications consume the SDK directly; agent workflows use the separately packaged Device CLI for device control. Protocol changes should align firmware, Core, documentation and tests in one MR.

The package has its own version, independent of firmware and IDE versions. These examples target ``@esp-vision/device-core@0.6.0`` and EV-MUX v4 only. v3 returns ``VERSION_MISMATCH`` and applications should request a firmware update. Declare a minor-locked range, record the resolved patch in the lockfile, and verify it in the public npm registry before installing; a dry run or an open MR alone does not publish it.

.. code-block:: console

   npm view @esp-vision/device-core@0.6.0 version dist.integrity
   npm install '@esp-vision/device-core@~0.6.0'

Node.js 22 is the Node host baseline. Browsers need a bundler/import map for package specifiers and Web Serial or a binary WebSocket bridge. Device Core contains no serial driver, network bridge, model or IDE UI. Node serial enumeration uses optional npm native bindings; Node mDNS discovery uses ``multicast-dns``. The separate Device CLI installs as ``@esp-vision/device-cli`` and provides the supported agent-facing device command. Pin npm versions and update lockfiles.

Application, Core and transport responsibilities
------------------------------------------------

.. figure:: ../../_static/esp-vision-architecture-adaptive.svg
   :align: center
   :alt: Host applications, Device Core, EV-MUX and firmware

   IDE / Device CLI / custom host apps → Device Core → EV-MUX → firmware; Knowledge MCP → documentation over HTTP

The same SVG is used by the project README and system architecture chapter. Host applications select devices and provide UI/workflow policy; Device Core owns the shared API, protocol and session state; EV-MUX defines runtime communication with the firmware. Byte adapters supply serial/socket I/O without parsing another protocol stack. Representative APIs in the figure do not replace the full API reference. Discovery and ROM flashing have separate lifecycles; the ROM loader does not carry image writes through EV-MUX.

Create one ``createDevice({ transport })`` object per device connection. The package root exports only this factory. Core owns parsing, request correlation, sessions, keepalive, REPL coordination and operation lifetimes. Applications own selection, presentation and policy. Transport adapters own physical connections and reliable raw bytes; bridges must neither acquire ownership nor re-encode EV-MUX.

The transport contract has two required methods. ``writeBytes(Uint8Array): Promise`` resolves after all bytes are accepted by the host connection and rejects failures. ``subscribe({ data, error, close })`` forwards raw bytes, errors and closure and must synchronously return an unsubscribe function. Optional ``connect({ role, signal })`` / ``disconnect()`` open and close the physical link. Core subscribes before connecting or handshaking; omit ``connect`` for an already open link. Short writes and WOULD_BLOCK are not completed writes. Unsubscribed connections must stop delivering data.

Standalone Node TCP example
---------------------------

Save the following as ``core-tcp.mjs`` in a project with the package installed and run ``node core-tcp.mjs <device-ip>``. The device must be online with v4 firmware; its default TCP port is 3232. This example uses a supplied address; discovery is described below.

.. code-block:: javascript

   import net from 'node:net'
   import { once } from 'node:events'
   import { createDevice } from '@esp-vision/device-core'

   const host = process.argv[2]
   if (!host) throw new Error('Usage: node core-tcp.mjs <device-ip>')
   const socket = new net.Socket()
   const transport = {
     subscribe({ data, error, close }) {
       socket.on('data', data)
       socket.on('error', error)
       socket.on('close', close)
       return () => {
         socket.off('data', data)
         socket.off('error', error)
         socket.off('close', close)
       }
     },
     async connect({ signal }) {
       socket.connect({ host, port: 3232 })
       await once(socket, 'connect', { signal })
     },
     writeBytes(bytes) {
       return new Promise((resolve, reject) => {
         socket.write(bytes, error => error ? reject(error) : resolve())
       })
     },
     async disconnect() { socket.destroy() },
   }
   const device = createDevice({ transport })
   const unsubscribe = device.on('python.output', text => process.stdout.write(text))
   try {
     await device.connect({ role: 'tcp' })
     console.log(await device.inspect({ fields: ['identity', 'capabilities'] }))
     console.log(await device.python.execute({ source: 'print(1 + 2)', completion: 'wait' }))
   } finally {
     try { await device.disconnect() }
     finally { unsubscribe() }
   }

``connect()`` negotiates ownership and probes the REPL, potentially interrupting existing Python programs. It is not a passive availability check. ``inspect()`` defaults to identity, capabilities and runtime; use ``fields`` to request ``network`` / ``storage`` explicitly. ``disconnect()`` releases ownership, ends pending work, unsubscribes and calls the transport close method. Always clean up in ``finally``, including after connection failure.

Browser Web Serial example
--------------------------

Call ``connectSerial()`` from a click handler in a secure context. Use ``role: 'uart'`` for an external USB-UART bridge, ``'usb'`` for USB CDC or ``'usj'`` for USB Serial/JTAG.

Node and Web Serial release both RTS and DTR by default for runtime UART, USB-OTG and USB-Serial-JTAG connections. This policy is independent of the USB vendor ID and interface role. Web Serial releases RTS first, then DTR, even for an explicit request to clear both lines or an open that completes after cancellation. A combined call can briefly assert the reset combination. Other explicit ``signals`` settings retain their requested values. Web Serial cannot control the initial line states before ``open()`` returns.

The firmware must report UART session ownership and baud negotiation support before Core tries a higher speed. Set ``allowReopenRetune: false`` in the browser adapter if reopening the port resets the board. Before the first write or speed change, the browser adapter can recover one ``BufferOverrunError`` by acquiring a reader from a replacement stream. The port stays open and Core discards any incomplete startup frame.

Web Serial skips line control if the port lacks ``setSignals`` or reports ``NotSupportedError`` on the first RTS request. If a supported port fails to release the lines, Web Serial and Node close it and return ``SERIAL_SIGNALS`` with the original error in ``cause``. Core does not try another speed.

.. code-block:: javascript

   import { createDevice } from '@esp-vision/device-core'
   import { serialTransport } from '@esp-vision/device-core/browser'

   async function connectSerial() {
     const port = await navigator.serial.requestPort()
     const device = createDevice({ transport: serialTransport({ port }) })
     const unsubscribe = device.on('python.output', text => console.log(text))
     try {
       await device.connect({ role: 'uart' })
       await device.python.execute({ source: 'print(123)', completion: 'wait' })
     } finally {
       try { await device.disconnect() }
       finally { unsubscribe() }
     }
   }

Browser networking uses a binary WebSocket bridge with the same transport contract and ``role: 'tcp'``. Adapters must check WebSocket OPEN, bound ``bufferedAmount`` and report disconnection; calling ``send`` does not prove device receipt. UIs should subscribe to ``state`` and handle unexpected closure. See :doc:`communication/host-integration <../communication/host-integration>` for bridging.

Files and interactive Python
----------------------------

These operations assume a connected ``device``. Receive output through ``device.on('python.output', handler)``. Upload and execution are separate; there is no implicit run-after-upload option.

.. code-block:: javascript

   const source = 'print("device-core example")\n'
   await device.files.write({ path: '/core-example.py', data: source })
   const readback = await device.files.read({ path: '/core-example.py', encoding: 'utf-8' })
   if (readback !== source) throw new Error('Readback mismatch')
   const run = await device.python.execute({ path: '/core-example.py', completion: 'start' })
   const result = await run.done
   console.log(result.ok, result.path)
   await device.files.remove({ path: '/core-example.py' })

   await device.python.input('print(123)\r')
   await device.control({ action: 'stop' })

``python.execute`` accepts exactly one of ``source`` and ``path``. ``completion: 'wait'`` awaits the result; ``'start'`` returns a handle with a ``done`` Promise. Upload success and startup do not prove execution completion. Infinite programs need ``control({ action: 'stop' })``, continued receive processing and an execution result; a stop ACK does not prove resource cleanup.

``files.list/read/write/remove/mkdir`` are the sole application file API. ``files.write`` accepts strings or ``Uint8Array``; SDK 0.3.0 sends both through ``file.write`` raw binary blocks with continuous native writes and SHA-256 commit. Firmware must advertise ``file.write.binary``; unsupported versions require an upgrade. Reads and directory operations currently use framed REPL. The filesystem must be mounted and writable with temporary-file space. Terminal input, automated scripts and filesystem helpers share one interpreter. Core rejects conflicting automated operations with ``DEVICE_BUSY``; applications must not inject terminal input into a REPL held by an automated operation. See :doc:`communication/python-files <../communication/python-files>` for details.

Wi-Fi configuration and status
------------------------------

.. code-block:: javascript

   await device.configure({ network: {
     credentials: { ssid: '<wifi-ssid>', password: '<wifi-password>' },
     enabled: true,
   }, timeout: 45000 })
   const { network } = await device.inspect({ fields: ['network'] })
   console.log(network.state, network.ipv4)
   await device.configure({ network: { enabled: false } })
   // Clear saved credentials and disable networking:
   // await device.configure({ network: { credentials: null } })

``configure`` applies partial updates: omitted fields stay unchanged. ``credentials: null`` clears saved credentials and disables networking; it cannot accompany ``enabled: true``. Credentials require both ``ssid`` and ``password``; use an empty password for an open network. Core correlates the transaction and waits for completion rather than returning only firmware acceptance. Combined changes are sequential, not atomic. On failure, ``error.completed`` / ``error.pending`` describe acknowledged changes and unfinished operations; Core does not roll back. Pass ``timeout`` and ``signal`` in the same request object.

Prefer USB for provisioning because network changes may disconnect TCP. Do not log credentials; queries do not return saved passwords. Release USB before establishing a TCP session rather than transferring its token.

Discovery and identity checks
-----------------------------

Firmware advertises ``_esp-vision._tcp.local`` with main-chip device ID, full board name, firmware version, canonical hostname and protocol version. The hostname is ``esp-vision-<full-board-name>-<last-6-mac-hex>-<firmware-version>`` and is consistent across serial, TCP, Python and discovery queries. Discovery does not connect to a device or acquire ownership; online does not mean idle.

Install the optional ``multicast-dns`` peer for Node discovery:

.. code-block:: javascript

   import { createDevice } from '@esp-vision/device-core'
   import { createNodeDiscovery } from '@esp-vision/device-core/discovery/node'
   import { tcpTransport } from '@esp-vision/device-core/node'

   const device = createDevice({ discovery: createNodeDiscovery() })
   const devices = await device.discover({ timeout: 3000 })
   const selected = devices.find(item => item.compatible && item.addresses.length)
   if (!selected) throw new Error('No compatible device found')
   const tcpAdapter = tcpTransport({ host: selected.addresses[0], port: selected.port })
   try {
       await device.connect({ transport: tcpAdapter, role: 'tcp', expectedDevice: selected })
       console.log(await device.inspect({ fields: ['identity'] }))
   } finally { await device.disconnect() }

Applications call ``device.discover()``. ``createNodeDiscovery()`` and ``createBridgeDiscovery()`` return providers with ``list({ timeout, signal })``, not ``discover()``; inject them through ``createDevice({ discovery: provider })``. SDK 0.8 exports ``inventory``, ``listSerial``, ``filterSerialPorts``, ``serialEntry``, ``transportFor`` from ``@esp-vision/device-core/node``. Inventory is passive unless ``probe: true``; transport constructors do not open links. Serial enumeration requires npm native prebuilds, without host Python. See :doc:`advanced`.

.. code-block:: javascript

   import { inventory } from '@esp-vision/device-core/node'

   const { devices, warnings } = await inventory({ timeout: 3000 })
   console.log(devices.map(({ interface, address, status }) => ({ interface, address, status })))
   console.warn(warnings)

The Node inventory combines OS serial enumeration and LAN discovery and returns ``devices``, ``warnings`` and ``sourcesAvailable``. By default it does not open candidates; ``probe: true`` connects to each one and may interrupt running Python. Use :doc:`advanced` for option defaults, candidate filtering and bundler asset handling.

Browsers inject ``createBridgeDiscovery('ws://127.0.0.1:8766/device')`` from ``@esp-vision/device-core/discovery`` using a local bridge. Browsers cannot natively enumerate DNS-SD. Results contain ``deviceId``, ``hostname``, ``board``, ``firmwareVersion``, ``addresses``, ``port`` and ``compatible``; bridge results may also contain ``connectionUrl``. The host builds a transport from the selection and passes ``expectedDevice`` to match ID and hostname before acquisition, protecting against stale DHCP addresses. This is not authentication. VLANs, multicast filtering and AP isolation may require manual addresses; refresh expired bridge handles.

Preview, logs and capture
-------------------------

.. code-block:: javascript

   const unsubscribePreview = device.on('preview', image => {
     const url = URL.createObjectURL(new Blob([image.data], { type: image.mimeType }))
     const previous = imageView.src
     imageView.src = url
     if (previous.startsWith('blob:')) URL.revokeObjectURL(previous)
   })
   const unsubscribeLog = device.on('log', text => systemLog.write(text))
   const image = await device.capture({ source: 'camera', format: 'jpeg', timeout: 15000 })
   // image: { data: Uint8Array, mimeType: 'image/jpeg', metadata }
   // Call unsubscribePreview()/unsubscribeLog() and revoke the final URL on UI teardown.

``imageView`` and ``systemLog`` are host UI objects. ``on`` returns an unsubscribe function. Image events and capture results contain raw JPEG bytes; UIs do not parse EV-MUX again. Core checks session and epoch before dispatch. Device programs trigger preview using ``img.flush()`` and frames may be dropped under congestion. Camera observation needs an executable VM and both ``debug.capture_frame`` and ``debug.capture_frame.observed.v1``. It only encodes the independent frame published by the application's last successful snapshot; it never initializes or physically captures from the sensor and never overwrites an application-held image. Missing safety support rejects before sending the RPC with ``UNSUPPORTED_OPERATION`` and an upgrade message. ``CAMERA_FRAME_NOT_READY`` means no valid published frame; ``NO_MEM`` reports failure to allocate the observation copy without failing the application snapshot. Connect with ``probeRepl: false`` to avoid interrupting an existing application.

``capture({ source: 'screen', format: 'jpeg' })`` calls dedicated ``debug.capture_screen`` and returns JPEG encoded from the last submitted LCD RGB565 frame. It runs in the VM task without camera calls or screen changes. An absent LCD returns ``NOT_SUPPORTED``; an uninitialized display or absent valid frame returns ``DISPLAY_NOT_READY``. It never falls back to the camera. Core reports unsupported capability on older firmware. High-throughput raw binary upload remains unimplemented. Hardware testing uses ``npm run test:hardware`` with ``--screen-output`` to display a pattern and save a screenshot; see :doc:`communication/validation <../communication/validation>`.

Reset, flashing and publication
-------------------------------

.. code-block:: javascript

   await device.control({ action: 'reset', mode: 'soft', timeout: 15000 })
   // await device.control({ action: 'reset', mode: 'hard' })
   // await device.control({ action: 'bootloader' })

Core coordinates a new ready epoch and REPL barrier for soft reset. Inspect current state after timeout/cancellation rather than replaying business operations. Hard reset and downloader entry invalidate the link; an acknowledged request does not prove the rebooted device is online.

ROM flashing remains a separate lifecycle under ``@esp-vision/device-core/firmware``. Hosts inject a ROM loader, approved images, chip/partition constraints and reset policy. Core ships no images and does not carry ROM download commands over EV-MUX. ``control({ action: 'bootloader' })`` only requests downloader entry; it does not flash. See :doc:`communication/interfaces <../communication/interfaces>` for physical handoff.

Package source, protocol tests and release automation are maintained together under ``host/device-core/``. IDEs and custom applications consume pinned npm versions; agent device workflows use the Device CLI. SDK-only changes run JS tests, schema/package checks and publication dry runs without a firmware build matrix. Package releases are independent of firmware versions; publication jobs and ``npm view`` establish registry availability. Version/capability negotiation and hardware validation still determine actual compatibility; see :doc:`communication/validation <../communication/validation>` for acceptance evidence.

Firmware update application entry
------------------------------------------

Use ``device.firmware.check()`` to fetch the official release feed and per-version metadata automatically; ``catalog`` is an optional override for custom sources. Use ``device.firmware.update({ release, openLoader, ... })`` to install a selected compatible release. The packaged CLI supplies its Node ROM adapter internally; CLI users do not configure a loader script. See :doc:`api` for complete catalog, cancellation and reset contracts; direct FirmwareFlashSession remains available to loader adapters.

Node hosts import ``openNodeRom`` from ``@esp-vision/device-core/node`` and pass ``openLoader: ({ signal }) => openNodeRom({ port, signal })``; no custom loader implementation is needed. Browser hosts provide ``openLoader`` for their Web Serial environment. Set ``mode: 'install'`` on check and update to provision a blank board; the default updates only the application.

Browser ROM flashing
---------------------------------

SDK 0.6.0 provides shared runtime serial and ROM adapters through the ``/browser`` entry point. Use webpack, Vite or esbuild in a Web Serial-capable browser over HTTPS or localhost. No Python installation, host-maintained tasmota adapter or package-manager patch is needed.

.. code-block:: javascript

   import { createDevice } from '@esp-vision/device-core'
   import { openBrowserRom } from '@esp-vision/device-core/browser'

   // Request permission inside the click handler, before unrelated awaits.
   const port = await navigator.serial.requestPort()
   // Release any runtime serial connection before opening the ROM adapter.
   const result = await createDevice().firmware.update({
     release: selectedRelease, board: selectedRelease.board,
     mode: 'update', // Explicit install requires qualified complete-image metadata.
     openLoader: ({ signal }) => openBrowserRom({ port, signal, logger: console }),
     onProgress: percent => updateProgress(percent),
   })
   if (result.needsReset) showManualReset()

``selectedRelease`` comes from ``firmware.check`` for the physical board. Core downloads and validates before acquiring the ROM port, validates chip/revision/security before stub startup, checks existing layout (update) or measured capacity (install), and verifies every written byte. Never replace missing metadata with guessed offsets or silently switch update to install. Keep the page and port alive until the Promise settles: cancellation applies before writing and cannot interrupt a started write/readback. For a separate chip-detection UI, retain one adapter, await ``initialize()``, then pass that adapter as ``openLoader``; close it in ``finally`` even if download/metadata validation fails before Core acquires it. Native USB may require physical reset after verified flashing. This ROM adapter is separate from runtime EV-MUX serial transport and TCP OTA.

SDK 0.6.0 pins official ``esptool-js@0.7.1``. It negotiates UART download speeds before compressed writes, handles direct USB-OTG ROM synchronization and validates bounded readback packets, their trailing MD5 and the complete write-range SHA-256. Runtime UART negotiation remains a separate EV-MUX lifecycle. Unsupported stubs and malformed SLIP packets remain explicit errors. The package root and Node entry points do not load this browser backend.
