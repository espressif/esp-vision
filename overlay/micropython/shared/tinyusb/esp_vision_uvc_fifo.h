/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

// Called under the DWC2 spinlock immediately after enabling a slave IN
// endpoint. A high-speed UVC packet targets the next 125 us microframe.
// Avoid a second interrupt to fill the FIFO when the entire packet fits.
static inline bool esp_vision_uvc_prime_fifo(dwc2_regs_t *dwc2, uint8_t epnum,
                                           xfer_ctl_t *xfer, uint16_t bytes)
{
    if (epnum != (USBD_UVC_EP_IN & 0x7f) || xfer->ff || !xfer->buffer ||
            !bytes || bytes > xfer->max_size || (dwc2->grstctl & GRSTCTL_TXFFLSH_Msk)) {
        return false;
    }
    const uint32_t words = dwc2->epin[epnum].dtxfsts & DTXFSTS_INEPTFSAV_Msk;
    if (words * 4 < bytes) {
        return false;
    }
    dwc2->diepempmsk &= ~TU_BIT(epnum);
    dfifo_write_packet(dwc2, epnum, xfer->buffer, bytes);
    xfer->buffer += bytes;
    return true;
}
