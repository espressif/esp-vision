// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0

export function signalFailure(lines, cause) {
  return Object.assign(new Error(`Could not release serial ${lines}`, { cause }), { code: 'SERIAL_SIGNALS' })
}
