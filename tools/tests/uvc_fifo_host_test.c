/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define USBD_UVC_EP_IN 0x84
#define GRSTCTL_TXFFLSH_Msk 0x20
#define DTXFSTS_INEPTFSAV_Msk 0xffff
#define TU_BIT(n) (1u << (n))

typedef struct {
    uint32_t grstctl;
    uint32_t diepempmsk;
    struct {
        uint32_t dtxfsts;
    } epin[8];
} dwc2_regs_t;

typedef struct {
    uint8_t *buffer;
    void *ff;
    uint16_t max_size;
} xfer_ctl_t;

static uint8_t packet[512];
static unsigned writes;

static void dfifo_write_packet(dwc2_regs_t *usb, uint8_t ep, const uint8_t *data, uint16_t size)
{
    assert(ep == 4 && data == packet && !(usb->diepempmsk & TU_BIT(4)));
    assert(size == 511 || size == 512);
    ++writes;
}

#include "esp_vision_uvc_fifo.h"

int main(void)
{
    dwc2_regs_t usb = {.diepempmsk = TU_BIT(4) | TU_BIT(1)};
    xfer_ctl_t xfer = {.buffer = packet, .max_size = sizeof(packet)};
    usb.epin[4].dtxfsts = 127;
    assert(!esp_vision_uvc_prime_fifo(&usb, 4, &xfer, 511));
    usb.epin[4].dtxfsts = 128;
    usb.grstctl = GRSTCTL_TXFFLSH_Msk;
    assert(!esp_vision_uvc_prime_fifo(&usb, 4, &xfer, 512));
    usb.grstctl = 0;
    usb.epin[1].dtxfsts = 128;
    assert(!esp_vision_uvc_prime_fifo(&usb, 1, &xfer, 512));
    assert(!esp_vision_uvc_prime_fifo(&usb, 4, &xfer, 0));
    assert(!esp_vision_uvc_prime_fifo(&usb, 4, &xfer, 513));
    xfer.ff = packet;
    assert(!esp_vision_uvc_prime_fifo(&usb, 4, &xfer, 512));
    xfer.ff = NULL;
    assert(!writes && xfer.buffer == packet && usb.diepempmsk == (TU_BIT(4) | TU_BIT(1)));
    assert(esp_vision_uvc_prime_fifo(&usb, 4, &xfer, 511));
    assert(writes == 1 && xfer.buffer == packet + 511 && usb.diepempmsk == TU_BIT(1));
    xfer.buffer = packet;
    assert(esp_vision_uvc_prime_fifo(&usb, 4, &xfer, 512));
    assert(writes == 2 && xfer.buffer == packet + 512 && usb.diepempmsk == TU_BIT(1));
    return 0;
}
