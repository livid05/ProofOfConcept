/* link_proto.c - STM32 <-> nRF52840 framing. See link_proto.h. */
#include "link_proto.h"

#include <string.h>

uint8_t Link_Crc8(const uint8_t *data, uint32_t len)
{
    uint8_t crc = 0;
    for (uint32_t i = 0; i < len; i++)
    {
        crc ^= data[i];
        for (uint32_t b = 0; b < 8U; b++)
            crc = (uint8_t)((crc & 0x80U) ? (((uint32_t)crc << 1) ^ 0x07U) : ((uint32_t)crc << 1));
    }
    return crc;
}

uint32_t Link_Encode(uint8_t type, const uint8_t *payload, uint8_t len, uint8_t *out)
{
    if (len > LINK_MAX_PAYLOAD)
        return 0;
    out[0] = LINK_SOF;
    out[1] = type;
    out[2] = len;
    if (len)
        memcpy(&out[3], payload, len);
    out[3U + len] = Link_Crc8(&out[1], 2U + len);
    return 4U + len;
}

void Link_RxInit(link_rx_t *r)
{
    memset(r, 0, sizeof *r);
}

uint8_t Link_RxFeed(link_rx_t *r, uint8_t byte)
{
    switch (r->state)
    {
    case 0:
        if (byte == LINK_SOF)
            r->state = 1;
        return 0;
    case 1:
        r->type = byte;
        r->state = 2;
        return 0;
    case 2:
        if (byte > LINK_MAX_PAYLOAD)
        {
            r->frames_bad++;
            r->state = byte == LINK_SOF ? 1 : 0;
            return 0;
        }
        r->len = byte;
        r->pos = 0;
        r->state = byte ? 3 : 4;
        return 0;
    case 3:
        r->payload[r->pos++] = byte;
        if (r->pos >= r->len)
            r->state = 4;
        return 0;
    default:
    {
        uint8_t buf[2 + LINK_MAX_PAYLOAD];
        buf[0] = r->type;
        buf[1] = r->len;
        memcpy(&buf[2], r->payload, r->len);
        r->state = 0;
        if (Link_Crc8(buf, 2U + r->len) == byte)
        {
            r->frames_ok++;
            return 1;
        }
        r->frames_bad++;
        if (byte == LINK_SOF)
            r->state = 1;
        return 0;
    }
    }
}
