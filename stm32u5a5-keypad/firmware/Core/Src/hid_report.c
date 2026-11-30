/* hid_report.c - keyboard and consumer report building. See hid_report.h. */
#include "hid_report.h"

#include <string.h>

uint8_t Hid_KbdApply(uint8_t report[HID_KBD_REPORT_LEN], uint8_t usage, uint8_t pressed)
{
    if (usage == 0U)
        return 1;
    if (usage >= 0xE0U && usage <= 0xE7U)
    {
        uint8_t bit = (uint8_t)(1U << (usage - 0xE0U));
        report[0] = pressed ? (uint8_t)(report[0] | bit) : (uint8_t)(report[0] & ~bit);
        return 1;
    }
    uint8_t *keys = &report[2];
    uint32_t found = HID_KBD_KEYS;
    for (uint32_t i = 0; i < HID_KBD_KEYS; i++)
    {
        if (keys[i] == usage)
        {
            found = i;
            break;
        }
    }
    if (pressed)
    {
        if (found < HID_KBD_KEYS)
            return 1; /* already in the report */
        for (uint32_t i = 0; i < HID_KBD_KEYS; i++)
        {
            if (keys[i] == 0U)
            {
                keys[i] = usage;
                return 1;
            }
        }
        return 0; /* seventh key: dropped */
    }
    if (found < HID_KBD_KEYS)
    {
        /* Remove it and close the gap so the others keep their order. */
        for (uint32_t i = found; i + 1U < HID_KBD_KEYS; i++)
            keys[i] = keys[i + 1U];
        keys[HID_KBD_KEYS - 1U] = 0;
    }
    return 1;
}

void Hid_KbdClear(uint8_t report[HID_KBD_REPORT_LEN])
{
    memset(report, 0, HID_KBD_REPORT_LEN);
}

uint8_t Hid_KbdSame(const uint8_t a[HID_KBD_REPORT_LEN], const uint8_t b[HID_KBD_REPORT_LEN])
{
    return memcmp(a, b, HID_KBD_REPORT_LEN) == 0;
}

void Hid_CqInit(hid_cq_t *c)
{
    memset(c, 0, sizeof *c);
}

static uint32_t CqFree(const hid_cq_t *c)
{
    uint32_t used = (uint32_t)(c->head + HID_CQ_SIZE - c->tail) % HID_CQ_SIZE;
    return HID_CQ_SIZE - 1U - used;
}

uint8_t Hid_CqTap(hid_cq_t *c, uint16_t usage)
{
    if (CqFree(c) < 2U)
    {
        c->dropped++;
        return 0;
    }
    c->q[c->head] = usage;
    c->head = (uint8_t)((c->head + 1U) % HID_CQ_SIZE);
    c->q[c->head] = 0;
    c->head = (uint8_t)((c->head + 1U) % HID_CQ_SIZE);
    return 1;
}

uint8_t Hid_CqPeek(const hid_cq_t *c, uint16_t *usage)
{
    if (c->head == c->tail)
        return 0;
    *usage = c->q[c->tail];
    return 1;
}

void Hid_CqPop(hid_cq_t *c)
{
    if (c->head != c->tail)
        c->tail = (uint8_t)((c->tail + 1U) % HID_CQ_SIZE);
}
