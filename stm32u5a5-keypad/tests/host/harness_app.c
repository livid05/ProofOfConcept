/* PC test of the whole v1 application (app.c) with fake hardware.
 *
 * The REAL app.c, key_engine.c, encoder.c, hid_report.c, link_proto.c and
 * tmr_analysis.c are compiled together with fakes for the clock, the matrix,
 * the TMR mux/ADC, the encoder pins, the USB layer and the UART. Time moves in
 * 125 us steps. Checks: TMR self-test and AUTO keys, USB reports, Num Lock,
 * encoder volume, busy endpoint ordering, keys held across a reconnect,
 * wireless frames, heartbeat, link loss, idle mode and the re-zero button.
 *
 * Build: tools/test-host-v1.sh (Linux/macOS) or tools/test-host.ps1 (Windows).
 */
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "stm32u5xx_hal.h"
#include "keyboard.h"
#include "link_proto.h"
#include "tmr_hw.h"

static int failures;
#define CHECK(expr)                                                                \
    do                                                                             \
    {                                                                              \
        if (!(expr))                                                               \
        {                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);                \
            failures++;                                                            \
        }                                                                          \
    } while (0)

/* ---- fake hardware ---------------------------------------------------------- */
GPIO_TypeDef fake_gpio_a, fake_gpio_b, fake_gpio_c;
volatile uint32_t keyboard_epoch;

static uint32_t fake_us;
static uint16_t matrix_closed;
static int32_t sensor_mv[16];
static uint16_t open_channels;
static uint32_t selected, fast_scans;
static uint8_t usb_cfg, usb_busy, host_leds, host_leds_known;
static uint8_t kbd_log[256][8];
static uint32_t kbd_count;
static uint16_t cc_log[64];
static uint32_t cc_count;

/* Frames the firmware wrote to the UART, decoded as the nRF would. */
static link_rx_t nrf_rx;
static uint8_t frame_type[256], frame_payload[256][16], frame_len[256];
static uint32_t frame_count;
/* Bytes waiting to be "received" from the nRF. */
static uint8_t rx_bytes[256];
static uint32_t rx_head, rx_tail;

static uint32_t Code(int32_t mv)
{
    return (uint32_t)(mv * 16383 / 3300);
}

uint32_t KeyClock_NowUs(void) { return fake_us; }
uint32_t HAL_GetTick(void) { return fake_us / 1000U; }
void HAL_GPIO_Init(GPIO_TypeDef *p, GPIO_InitTypeDef *i) { (void)p; (void)i; }
void HAL_GPIO_WritePin(GPIO_TypeDef *p, uint16_t n, GPIO_PinState s) { (void)p; (void)n; (void)s; }
uint32_t __get_PRIMASK(void) { return 0; }
void __disable_irq(void) {}
void __set_PRIMASK(uint32_t m) { (void)m; }
void __WFI(void) {}
void Error_Handler(void) {}

void Matrix_GpioInit(void) {}
uint16_t Matrix_ReadRaw(void) { return matrix_closed; }

uint32_t TmrHw_Init(void) { return 0; }
void TmrHw_Select(uint32_t c) { selected = c; }
void TmrHw_WaitUs(uint32_t us) { (void)us; }
uint32_t TmrHw_ReadCode(void) { return Code(sensor_mv[selected]); }
uint32_t TmrHw_ReadSum(uint32_t n) { return n * Code(sensor_mv[selected]); }
uint32_t TmrHw_ReadVddaMv(void) { return 3300; }
void TmrHw_PullProbe(uint32_t c, uint32_t *up, uint32_t *down)
{
    selected = c;
    if (open_channels & (1U << c))
    {
        *up = 16383; /* a floating input follows the pull-up ... */
        *down = 0;   /* ... and the pull-down */
    }
    else
    {
        *up = *down = Code(sensor_mv[c]); /* a sensor holds its voltage */
    }
}
void TmrHw_FastBegin(void) {}
uint32_t TmrHw_CyclesPerUs(void) { return 160; }
void TmrHw_FastSetSampling(uint32_t s) { (void)s; }
void TmrHw_FastPrime(uint8_t r, uint32_t w) { (void)r; (void)w; }
uint32_t TmrHw_FastScan(const tmr_fast_cfg_t *cfg, uint8_t reverse, uint32_t sums[16], uint32_t *m)
{
    (void)reverse;
    (void)m;
    fast_scans++;
    for (uint32_t c = 0; c < 16; c++)
        sums[c] = (open_channels & (1U << c)) ? 0U : cfg->samples * Code(sensor_mv[c]);
    return 8000;
}
uint8_t TmrHw_ButtonDown(void) { return 0; }
static uint8_t fake_lft = 1;
uint32_t TmrHw_SamplingCycles(void) { return 12; }
uint8_t TmrHw_SetLowFreqTrigger(uint8_t on) { fake_lft = on; return on; }
uint8_t TmrHw_LowFreqTrigger(void) { return fake_lft; }
void TmrHw_Led(uint8_t on) { (void)on; }

uint8_t Keyboard_IsConfigured(void) { return usb_cfg; }
uint8_t Keyboard_HostLeds(void) { return host_leds; }
uint8_t Keyboard_HostLedsKnown(void) { return host_leds_known; }
void Keyboard_Idle(void) {}
uint8_t Keyboard_SendReport(const uint8_t r[8])
{
    if (!usb_cfg || usb_busy || kbd_count >= 256)
        return 0;
    memcpy(kbd_log[kbd_count++], r, 8);
    return 1;
}
uint8_t Consumer_SendReport(uint16_t usage)
{
    if (!usb_cfg || usb_busy || cc_count >= 64)
        return 0;
    cc_log[cc_count++] = usage;
    return 1;
}

uint32_t SystemCoreClock = 160000000U;

/* Fake crash/reset diagnostics and watchdog. */
static uint32_t wd_kicks, wd_started;
void SysDiag_WatchdogStart(void) { wd_started++; }
void SysDiag_WatchdogKick(void) { wd_kicks++; }
const char *SysDiag_ResetText(void) { return "power-up (or the supply dipped)"; }
uint32_t SysDiag_FaultCount(void) { return 0; }

/* Fake console: a terminal that can be opened, a text log and typed keys. */
static uint8_t term_open;
static uint32_t term_opens;
static char con_text[65536];
static uint32_t con_len;
static const char *con_input;
uint32_t Cdc_Write(const char *d, uint32_t n)
{
    if (!term_open)
        return 0;
    for (uint32_t i = 0; i < n && con_len + 1U < sizeof con_text; i++)
        con_text[con_len++] = d[i];
    con_text[con_len] = 0;
    return n;
}
void Cdc_Task(void) {}
int32_t Cdc_GetChar(void) { return (con_input && *con_input) ? (int32_t)(uint8_t)*con_input++ : -1; }
uint8_t Cdc_TerminalOpen(void) { return term_open && usb_cfg; }
uint32_t Cdc_OpenCount(void) { return term_opens; }
uint32_t Cdc_Dropped(void) { return 0; }
static void ConClear(void) { con_len = 0; con_text[0] = 0; }
static uint8_t ConHas(const char *s) { return strstr(con_text, s) != NULL; }

void LinkUart_Init(uint32_t baud) { (void)baud; }
uint8_t LinkUart_Write(const uint8_t *d, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
    {
        if (Link_RxFeed(&nrf_rx, d[i]) && frame_count < 256)
        {
            frame_type[frame_count] = nrf_rx.type;
            frame_len[frame_count] = nrf_rx.len;
            memcpy(frame_payload[frame_count], nrf_rx.payload, nrf_rx.len);
            frame_count++;
        }
    }
    return 1;
}
int32_t LinkUart_Read(void)
{
    if (rx_tail == rx_head)
        return -1;
    return rx_bytes[rx_tail++ % 256U];
}

/* ---- helpers ------------------------------------------------------------------ */
static void Step(uint32_t scans)
{
    for (uint32_t i = 0; i < scans; i++)
    {
        fake_us += 125;
        App_Task();
    }
}
static void Ms(uint32_t ms) { Step(ms * 8U); }

static void NrfSend(uint8_t type, uint8_t value)
{
    uint8_t f[LINK_MAX_FRAME];
    uint32_t n = Link_Encode(type, &value, 1, f);
    for (uint32_t i = 0; i < n; i++)
        rx_bytes[rx_head++ % 256U] = f[i];
}

/* Runs ms milliseconds while the nRF reports "connected" every 100 ms. */
static void MsWithNrf(uint32_t ms)
{
    for (uint32_t i = 0; i < ms; i++)
    {
        if (i % 100U == 0U)
            NrfSend(LINK_T_STATUS, LINK_STATUS_CONNECTED);
        Ms(1);
    }
}

static const uint8_t *LastKbd(void) { return kbd_count ? kbd_log[kbd_count - 1] : NULL; }
static uint8_t IsZero(const uint8_t *r)
{
    static const uint8_t z[8] = {0};
    return r && memcmp(r, z, 8) == 0;
}
static int FindFrame(uint32_t from, uint8_t type, uint8_t key)
{
    for (uint32_t i = from; i < frame_count; i++)
        if (frame_type[i] == type && (key == 0 || frame_payload[i][2] == key))
            return (int)i;
    return -1;
}

/* Encoder pins: A = PA0, B = PA1, switch = PA4 (low = pressed). */
static void EncPins(uint8_t a, uint8_t b)
{
    fake_gpio_a.IDR = (fake_gpio_a.IDR & ~3U) | (a ? 1U : 0U) | (b ? 2U : 0U);
}

int main(void)
{
    for (int c = 0; c < 16; c++)
        sensor_mv[c] = 1650;
    open_channels = 1U << 7; /* hole 8 is empty on the bench */
    fake_gpio_a.IDR = 0xFFFF; /* pull-ups: encoder at rest, switch open */
    fake_gpio_c.IDR = 0xFFFF; /* SW3 open */

    /* A. Power-up self-test and AUTO keys. */
    App_Init();
    CHECK(app_tmr_init_error == 0);
    CHECK(app_vdda_mv == 3300);
    CHECK(app_tmr_usable_mask == 0xFF7F);
    CHECK(wd_started == 1);

    /* B. No PC on USB: one-way wireless mode sends to the nRF, nothing to USB. */
    Ms(50);
    CHECK(app_route == 2);
    matrix_closed = 1U;
    Ms(5);
    matrix_closed = 0;
    Ms(20);
    CHECK(kbd_count == 0);

    /* C. USB connects: "all up" first, then a Num Lock tap (host has it off). */
    usb_cfg = 1;
    host_leds_known = 1;
    host_leds = 0;
    keyboard_epoch++;
    Ms(10);
    CHECK(app_route == 1);
    CHECK(kbd_count >= 1 && IsZero(kbd_log[0]));
    Ms(400);
    CHECK(kbd_count == 3 && kbd_log[1][2] == 0x53 && IsZero(kbd_log[2]));
    host_leds = 1;

    /* D. Mechanical K1 (KP7). */
    kbd_count = 0;
    matrix_closed = 1U;
    Ms(1);
    CHECK(LastKbd() && LastKbd()[2] == 0x5F);
    matrix_closed = 0;
    Ms(15);
    CHECK(kbd_count == 2 && IsZero(LastKbd()));

    /* E. Magnetic K2 (KP8) on mux channel 6: 200 mV is past the 150 mV point. */
    kbd_count = 0;
    sensor_mv[6] = 1450;
    Ms(1);
    CHECK(LastKbd() && LastKbd()[2] == 0x60);
    sensor_mv[6] = 1650;
    Ms(1);
    CHECK(kbd_count == 2 && IsZero(LastKbd()));

    /* F. Encoder: one clockwise detent = Volume Up tap. */
    EncPins(1, 0);
    Ms(1);
    EncPins(0, 0);
    Ms(1);
    EncPins(0, 1);
    Ms(1);
    EncPins(1, 1);
    Ms(3);
    CHECK(cc_count == 2 && cc_log[0] == 0x00E9 && cc_log[1] == 0);

    /* G. Encoder click = Mute tap (after the 5 ms debounce). */
    fake_gpio_a.IDR &= ~0x10U;
    Ms(10);
    fake_gpio_a.IDR |= 0x10U;
    Ms(10);
    CHECK(cc_count == 4 && cc_log[2] == 0x00E2 && cc_log[3] == 0);

    /* H. Busy endpoint: a quick press and release both arrive, in order. */
    kbd_count = 0;
    usb_busy = 1;
    matrix_closed = 1U << 2; /* K3 = KP9 */
    Ms(1);
    matrix_closed = 0;
    Ms(15);
    CHECK(kbd_count == 0);
    usb_busy = 0;
    Ms(2);
    CHECK(kbd_count == 2 && kbd_log[0][2] == 0x61 && IsZero(kbd_log[1]));

    /* I. A key held across a USB reconnect is ignored until released. */
    kbd_count = 0;
    matrix_closed = 1U;
    Ms(1);
    CHECK(kbd_count == 1 && kbd_log[0][2] == 0x5F);
    keyboard_epoch++;
    Ms(5);
    CHECK(kbd_count == 2 && IsZero(kbd_log[1]));
    Ms(400); /* Num Lock already on: no tap this time */
    CHECK(kbd_count == 2);
    matrix_closed = 0;
    Ms(15);
    CHECK(kbd_count == 2);
    matrix_closed = 1U;
    Ms(1);
    CHECK(kbd_count == 3 && kbd_log[2][2] == 0x5F);
    matrix_closed = 0;
    Ms(15);

    /* J. Wireless: USB gone, the nRF reports a BLE host. */
    usb_cfg = 0;
    uint32_t f0 = frame_count;
    MsWithNrf(20);
    CHECK(app_route == 2 && app_link_up == 1 && app_ble_connected == 1);
    int zero_frame = FindFrame(f0, LINK_T_KBD, 0);
    CHECK(zero_frame >= 0 && IsZero(frame_payload[zero_frame]));
    uint32_t f1 = frame_count;
    matrix_closed = 1U << 3; /* K4 = KP- */
    MsWithNrf(2);
    CHECK(FindFrame(f1, LINK_T_KBD, 0x56) >= 0); /* KP- is not affected by Num Lock */
    matrix_closed = 0;
    MsWithNrf(15);
    uint32_t f1b = frame_count;
    matrix_closed = 1U; /* K1 = KP7: host LED state unknown -> top-row '7' */
    MsWithNrf(2);
    CHECK(FindFrame(f1b, LINK_T_KBD, 0x24) >= 0 && FindFrame(f1b, LINK_T_KBD, 0x5F) < 0);
    matrix_closed = 0;
    MsWithNrf(15);
    matrix_closed = 0;
    MsWithNrf(15);
    CHECK(frame_count > 0 && frame_type[frame_count - 1] == LINK_T_KBD &&
          IsZero(frame_payload[frame_count - 1]));
    /* Heartbeat: HELLO with version 1.0 and the current report repeated. */
    uint32_t f2 = frame_count;
    MsWithNrf(300);
    int hello = FindFrame(f2, LINK_T_HELLO, 0);
    /* version 1.0, crashes, uptime (2 bytes), then the start of the reset text */
    CHECK(hello >= 0 && frame_len[hello] == LINK_MAX_PAYLOAD && frame_payload[hello][0] == 1);
    CHECK(hello >= 0 && frame_payload[hello][2] == 0 && memcmp(&frame_payload[hello][5], "power-up (o", 11) == 0);
    CHECK(FindFrame(f2, LINK_T_KBD, 0) >= 0);
    /* The BLE host says Num Lock is off: one tap. */
    uint32_t f3 = frame_count;
    NrfSend(LINK_T_LEDS, 0);
    MsWithNrf(5);
    int nl = FindFrame(f3, LINK_T_KBD, 0x53);
    CHECK(nl >= 0 && (uint32_t)nl + 1U < frame_count && IsZero(frame_payload[nl + 1]));

    /* K. Encoder over wireless. */
    uint32_t f4 = frame_count;
    EncPins(1, 0);
    MsWithNrf(1);
    EncPins(0, 0);
    MsWithNrf(1);
    EncPins(0, 1);
    MsWithNrf(1);
    EncPins(1, 1);
    MsWithNrf(5);
    int cc = FindFrame(f4, LINK_T_CONSUMER, 0);
    CHECK(cc >= 0 && frame_payload[cc][0] == 0xE9 && frame_payload[cc][1] == 0);
    CHECK(FindFrame((uint32_t)cc + 1U, LINK_T_CONSUMER, 0) >= 0);

    /* L. The nRF stops answering: link marked down after 1 s, but one-way mode
     * keeps sending (the nRF may simply have no return wire), heartbeat included.
     */
    uint32_t f5 = frame_count;
    Ms(1200);
    CHECK(app_link_up == 0 && app_route == 2);
    CHECK(FindFrame(f5, LINK_T_HELLO, 0) >= 0);

    /* L2. Two-way: the nRF is back but says its dongle is not answering, so the
     * keys go nowhere; once the dongle answers, wireless again.
     */
    for (uint32_t i = 0; i < 300; i++)
    {
        if (i % 100U == 0U)
            NrfSend(LINK_T_STATUS, 0);
        Ms(1);
    }
    CHECK(app_link_up == 1 && app_ble_connected == 0 && app_route == 0);
    MsWithNrf(300);
    CHECK(app_link_up == 1 && app_ble_connected == 1 && app_route == 2);

    /* M. Idle: after 5 s, one scan per ms; a key press wakes it at once. */
    Ms(5100);
    CHECK(app_idle == 1);
    uint32_t scans = app_scan_count;
    Ms(100);
    uint32_t idle_scans = app_scan_count - scans;
    CHECK(idle_scans >= 99 && idle_scans <= 101);
    matrix_closed = 1U;
    Ms(2);
    CHECK(app_idle == 0);
    scans = app_scan_count;
    Ms(10);
    CHECK(app_scan_count - scans == 80);
    matrix_closed = 0;
    Ms(20);

    /* N. SW3 re-zero: a drifted sensor is re-measured, not read as a press. */
    sensor_mv[6] = 1590; /* 60 mV of drift */
    uint32_t before = fast_scans;
    fake_gpio_c.IDR &= ~0x2000U;
    Ms(50);
    fake_gpio_c.IDR |= 0x2000U;
    Ms(30);
    CHECK(fast_scans - before >= 256U);
    sensor_mv[6] = 1590 - 140; /* 140 mV below the new rest: under 150 mV */
    Ms(2);
    CHECK((app_keys_down_mask & 2U) == 0);
    sensor_mv[6] = 1590 - 160;
    Ms(2);
    CHECK((app_keys_down_mask & 2U) != 0);

    /* O. Console: banner on open, key events, commands, learn mode. */
    sensor_mv[6] = 1590; /* let go of K2 from step N */
    Ms(5);
    usb_cfg = 1;
    keyboard_epoch++;
    Ms(400);
    ConClear();
    term_open = 1;
    term_opens++;
    Ms(5);
    CHECK(ConHas("=== Keypad U5A5 v1.0 console ==="));
    CHECK(ConHas("hole 8  --   OPEN"));
    CHECK(ConHas("15 of 16 inputs have a working sensor"));
    CHECK(ConHas("K15  Backspace"));
    ConClear();
    matrix_closed = 1U << 14; /* K15 mechanical */
    Ms(2);
    matrix_closed = 0;
    Ms(15);
    CHECK(ConHas("K15 DOWN Backspace switch"));
    CHECK(ConHas("K15 up   held"));
    ConClear();
    sensor_mv[6] = 1590 - 250; /* K2 magnetic (rest was re-zeroed to 1590) */
    Ms(2);
    sensor_mv[6] = 1590;
    Ms(2);
    CHECK(ConHas("K2  DOWN KP8       magnet          hole 7"));
    CHECK(ConHas("deepest 250 mV"));
    ConClear();
    con_input = "s";
    Ms(1);
    CHECK(ConHas("route USB"));
    CHECK(ConHas("last reset: power-up"));
    CHECK(wd_kicks > 1000); /* fed on every pass of the main loop */
    ConClear();
    /* nRF text lines (LINK_T_LOG, in pieces): events always, '~' status only after 'n'. */
    {
        static const char *const parts[] = {"dongle answering", "\n", "~status line", "\n"};
        for (uint32_t i = 0; i < 4; i++)
        {
            uint8_t f[LINK_MAX_FRAME];
            uint32_t n = Link_Encode(LINK_T_LOG, (const uint8_t *)parts[i], (uint8_t)strlen(parts[i]), f);
            for (uint32_t j = 0; j < n; j++)
                rx_bytes[rx_head++ % 256U] = f[j];
        }
        Ms(2);
        CHECK(ConHas("nRF: dongle answering"));
        CHECK(!ConHas("status line"));
        con_input = "n";
        Ms(1);
        uint8_t f[LINK_MAX_FRAME];
        uint32_t n = Link_Encode(LINK_T_LOG, (const uint8_t *)"~status line\n", 13, f);
        for (uint32_t j = 0; j < n; j++)
            rx_bytes[rx_head++ % 256U] = f[j];
        Ms(2);
        CHECK(ConHas("nRF: status line"));
        con_input = "n";
        Ms(1);
        ConClear();
    }
    ConClear();
    con_input = "p";
    Ms(2);
    CHECK(ConHas("ADC sweep") && ConHas("now back to 12-cycle sampling, LF trigger on"));
    CHECK(fake_lft == 1);
    ConClear();
    con_input = "r";
    Ms(300);
    CHECK(ConHas("raw mV from rest:") && ConHas("switch contacts closed: none"));
    con_input = "r";
    Ms(1);

    /* Learn: odd keys are magnetic on a new input, even keys are mechanical. */
    for (int c = 0; c < 16; c++)
        sensor_mv[c] = 1650;
    ConClear();
    con_input = "m";
    Ms(2);
    CHECK(ConHas("press K1 (KP7)"));
    kbd_count = 0;
    static const uint8_t new_hole[15] = {3, 0, 9, 0, 12, 0, 14, 0, 2, 0, 1, 0, 16, 0, 11};
    for (uint32_t k = 0; k < 15; k++)
    {
        if (new_hole[k])
        {
            sensor_mv[new_hole[k] - 1] = 1650 - 400;
            Ms(3);
            sensor_mv[new_hole[k] - 1] = 1650;
            Ms(3);
        }
        else
        {
            matrix_closed = 1U << k;
            Ms(2);
            matrix_closed = 0;
            Ms(15);
        }
    }
    Ms(20);
    {
        uint32_t typed = 0; /* "all keys up" reports are fine, keys are not */
        for (uint32_t i = 0; i < kbd_count; i++)
            typed += !IsZero(kbd_log[i]);
        CHECK(typed == 0); /* nothing typed while learning */
    }
    CHECK(ConHas("K1 = hole 3") && ConHas("K15 = hole 11") && ConHas("K2 skipped"));
    /* Mechanical keys keep their old hole unless a magnet claimed it (K12's
     * hole 9 went to K3), so the result is fixed and checked exactly.
     */
    CHECK(ConHas("#define V1_KEY_OF_CHANNEL {11, 9, 1, 4, 10, 8, 2, 0, 3, 0, 15, 5, 0, 7, 0, 13}"));
    /* The new table is live: hole 3 is now K1 (KP7). */
    kbd_count = 0;
    sensor_mv[2] = 1650 - 300;
    Ms(2);
    CHECK(LastKbd() && LastKbd()[2] == 0x5F);
    sensor_mv[2] = 1650;
    Ms(2);
    /* 't' re-runs the self-test and prints the table. */
    ConClear();
    con_input = "t";
    Ms(2);
    CHECK(ConHas("hole 3  K1   OK") || ConHas("hole 3  K1 "));
    term_open = 0;

    if (failures)
    {
        printf("%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("PASS: v1 application (self-test, USB, Num Lock, encoder, busy USB, reconnect, wireless, "
           "heartbeat, link loss, idle, re-zero, console, wiring learn)\n");
    return 0;
}
