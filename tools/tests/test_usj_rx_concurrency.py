# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run maintained USJ RX functions with concurrent ISR/task producer shims."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from test_jpeg_validation import function

ROOT = Path(__file__).resolve().parents[2]
HARNESS = r'''
#include <assert.h>
#include <stdbool.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdlib.h>
#define ringbuf_get upstream_ringbuf_get
#include "py/ringbuf.h"
#undef ringbuf_get
static pthread_mutex_t rx_mux=PTHREAD_MUTEX_INITIALIZER;
static _Thread_local unsigned lock_depth;
static void enter(pthread_mutex_t *p) { assert(!lock_depth);pthread_mutex_lock(p);lock_depth=1; }
static void leave(pthread_mutex_t *p) { assert(lock_depth==1);lock_depth=0;pthread_mutex_unlock(p); }
#define portENTER_CRITICAL(p) enter(p)
#define portEXIT_CRITICAL(p) leave(p)
#define portENTER_CRITICAL_ISR(p) enter(p)
#define portEXIT_CRITICAL_ISR(p) leave(p)
static int ringbuf_get(ringbuf_t *p) { assert(lock_depth==1);return upstream_ringbuf_get(p); }
static uint8_t storage[2048],rx_buf[64];
static ringbuf_t stdin_ringbuf={storage,sizeof(storage),0,0};
static uint32_t ev_transport_rx_ring_full[3];
static _Thread_local bool in_isr;
static bool xPortInIsrContext(void) { return in_isr; }
static bool ev_stdio_mux_enabled_flag=true;
static const int mp_interrupt_char=3;
static void mp_sched_keyboard_interrupt(void) { abort(); }
#define USB_SERIAL_JTAG_PACKET_SZ_BYTES 64
#define TOTAL_BYTES (1024*1024)
static size_t sent;
static uint8_t pattern(size_t i) { return (uint8_t)((i*73+(i>>8)*11+29)&255); }
static size_t usb_serial_jtag_ll_read_rxfifo(uint8_t *buffer,size_t count) {
    assert(lock_depth==1);
    if(count>TOTAL_BYTES-sent)count=TOTAL_BYTES-sent;
    for(size_t i=0;i<count;i++)buffer[i]=pattern(sent++);
    return count;
}
'''
CASES = r'''
static void *producer(void *isr) {
    in_isr=isr!=NULL;
    for(;;) {
        usb_serial_jtag_handle_rx();
        portENTER_CRITICAL(&rx_mux);
        bool finished=sent==TOTAL_BYTES;
        portEXIT_CRITICAL(&rx_mux);
        if(finished)break;
        sched_yield();
    }
    return NULL;
}
int main(void) {
    pthread_t irq,poll;
    assert(pthread_create(&irq,NULL,producer,(void *)1)==0);
    assert(pthread_create(&poll,NULL,producer,NULL)==0);
    for(size_t i=0;i<TOTAL_BYTES;) {
        int byte=usb_serial_jtag_rx_chr();
        if(byte<0){sched_yield();continue;}
        assert(byte==pattern(i++));
    }
    pthread_join(irq,NULL);pthread_join(poll,NULL);
    assert(usb_serial_jtag_rx_chr()==-1);
    assert(stdin_ringbuf.iget==stdin_ringbuf.iput);
    return 0;
}
'''


class UsjRxConcurrencyTests(unittest.TestCase):
    def test_irq_poll_and_cross_core_consumer_preserve_binary_order_across_wraps(self):
        compiler = shutil.which('cc')
        if not compiler:
            self.skipTest('C compiler unavailable')
        source = (ROOT / 'overlay/micropython/ports/esp32/usb_serial_jtag.c').read_text()
        code = ''.join(function(source, signature) for signature in (
            'static void usb_serial_jtag_handle_rx(', 'int usb_serial_jtag_rx_chr('))
        with tempfile.TemporaryDirectory(prefix='usj-rx-') as directory:
            work = Path(directory)
            (work / 'py').mkdir()
            shutil.copyfile(ROOT / 'lib/micropython/py/ringbuf.h', work / 'py/ringbuf.h')
            (work / 'py/mpconfig.h').write_text('#pragma once\n')
            (work / 'rx.c').write_text(HARNESS + code + CASES)
            binary = work / 'rx'
            result = subprocess.run([compiler, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                                     '-pthread', '-I', str(work), '-I', str(ROOT / 'lib/micropython'),
                                     str(work / 'rx.c'), '-o', str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([binary], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
