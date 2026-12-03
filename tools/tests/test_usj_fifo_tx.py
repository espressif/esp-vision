# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise maintained TX functions against a FIFO with destructive reads."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from test_jpeg_validation import function

ROOT = Path(__file__).resolve().parents[2]
HARNESS = r'''
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
static uint8_t output[256];
static size_t tx_count,tx_limit,rx_reads,flushes;
struct FifoRegister {
    operator uint32_t() volatile { ++rx_reads;return 0x5a; }
    void operator=(uint32_t value) volatile { assert(tx_count<tx_limit);output[tx_count++]=value; }
};
static struct { struct { FifoRegister val; } ep1; } USB_SERIAL_JTAG;
static bool usb_serial_jtag_ll_txfifo_writable() { return tx_count<tx_limit; }
static void usb_serial_jtag_ll_txfifo_flush() { ++flushes; }
static void usb_serial_jtag_ll_ena_intr_mask(unsigned) {}
using TickType_t=uint32_t;
static TickType_t xTaskGetTickCount() { return 0; }
#define pdMS_TO_TICKS(x) (x)
#define USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY 8
#define USB_SERIAL_JTAG_PACKET_SZ_BYTES 64
static bool terminal_connected=true;
'''
CASES = r'''
int main() {
    // The SDK-style read/modify/write demonstrably consumes an RX byte.
    tx_limit=1;
    uint32_t value=USB_SERIAL_JTAG.ep1.val;
    USB_SERIAL_JTAG.ep1.val=(value&~255U)|0x41;
    assert(rx_reads==1);
    rx_reads=tx_count=0;
    const char data[]="binary\0\r\n\x03\x1e\x1f";
    tx_limit=3;
    assert(usb_serial_jtag_tx_some(data,sizeof(data))==3);
    assert(tx_count==3&&flushes==1&&!memcmp(output,data,3));
    assert(usb_serial_jtag_tx_some(data,sizeof(data))==0);
    assert(usb_serial_jtag_tx_some(nullptr,5)==0);
    assert(usb_serial_jtag_tx_some(data,0)==0);
    assert(rx_reads==0);
    tx_count=flushes=0;tx_limit=128;
    char burst[96];for(size_t i=0;i<sizeof(burst);++i)burst[i]=(char)i;
    assert(usb_serial_jtag_tx_strn_count(burst,sizeof(burst))==sizeof(burst));
    assert(tx_count==sizeof(burst)&&flushes==1&&!memcmp(output,burst,sizeof(burst)));
    assert(rx_reads==0);
}
'''


class UsjFifoTxTests(unittest.TestCase):
    def test_tx_never_reads_shared_rx_fifo_register(self):
        compiler = shutil.which('c++')
        if not compiler:
            self.skipTest('C++ compiler unavailable')
        source = (ROOT / 'overlay/micropython/ports/esp32/usb_serial_jtag.c').read_text()
        code = ''.join(function(source, signature) for signature in (
            'static size_t usb_serial_jtag_write_txfifo(',
            'size_t usb_serial_jtag_tx_strn_count(', 'size_t usb_serial_jtag_tx_some('))
        with tempfile.TemporaryDirectory(prefix='usj-fifo-') as directory:
            path = Path(directory)
            (path / 'tx.cpp').write_text(HARNESS + code + CASES)
            binary = path / 'tx'
            result = subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror',
                                     str(path / 'tx.cpp'), '-o', str(binary)],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([binary], capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
