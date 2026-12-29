# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Emit four Annex B frames as base64 chunks for off-device A/B decoding."""
import binascii
import h264
import image


def main():
    frame = image.Image(320, 240, image.RGB565)
    frame.clear()
    for x, color in ((0, (255, 0, 0)), (110, (0, 255, 0)), (220, (0, 0, 255))):
        frame.draw_rectangle((x, 0, 100, 240), color=color, fill=True)
    checksum = binascii.crc32(frame.bytearray())
    encoder = h264.H264Encoder(320, 240)
    try:
        for _ in range(4):
            packet = encoder.encode(frame)
            assert checksum == binascii.crc32(frame.bytearray())
            for offset in range(0, len(packet), 180):
                print('NAL', binascii.b2a_base64(packet[offset:offset + 180]).strip().decode())
    finally:
        encoder.close()
    print('COLOR_PASS')


main()
