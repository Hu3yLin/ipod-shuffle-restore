/*
 * CRC-32 (IEEE 802.3, reflected polynomial 0xEDB88320), used by ZIP.
 * SPDX-License-Identifier: MIT
 */
#include "isr.h"

uint32_t crc32_calc(uint32_t crc, const uint8_t *data, size_t len)
{
    size_t i;
    int k;

    crc = ~crc;
    for (i = 0; i < len; i++) {
        crc ^= data[i];
        for (k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1));
    }
    return ~crc;
}
