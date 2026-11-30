/* app.c - the v1 numpad application.
 *
 * Every V1_SCAN_PERIOD_US (125 us):
 *   1. read the 4 x 4 matrix (about 24 us)
 *   2. read all 16 TMR inputs with the pipelined register-level ADC scan
 *   3. sample the encoder and its switch
 *   4. feed everything to the key engine and update the keyboard report
 * Between scans, the main loop moves reports out: to USB when a PC has
 * configured the board, otherwise to the nRF52840 over the UART link when it
 * reports a Bluetooth host. Reports are full key state, so switching between
 * the two never leaves a key stuck: on every switch the old path gets
 * "all keys up" and keys still held are ignored until they are released.
 *
 * Console: a USB serial port (tools/keypad-console.ps1) shows every key event
 * with its key number, label and source, and takes one-letter commands
 * (h for the list). Text is only produced while a terminal has the port open.
 *
 * Bench status: see docs/STATUS.md.
 */
#include "app.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "board_config.h"
#include "encoder.h"
#include "hid_report.h"
#include "key_clock.h"
#include "key_engine.h"
#include "key_matrix.h"
#include "keyboard.h"
#include "link_proto.h"
#include "link_uart.h"
#include "main.h"
#include "tmr_analysis.h"
#include "tmr_config.h"
#include "sysdiag.h"
#include "tmr_hw.h"
#include "v1_config.h"

_Static_assert(V1_KEYS <= MATRIX_KEYS, "every key needs a matrix position");
_Static_assert(V1_KEYS <= 16U, "key masks are 16 bits");

volatile uint32_t app_scan_count, app_scan_late, app_scan_last_us, app_scan_max_us;
volatile uint32_t app_tmr_scan_cycles, app_tmr_init_error, app_vdda_mv;
volatile uint16_t app_tmr_usable_mask, app_keys_down_mask;
volatile uint32_t app_rollover_dropped, app_usb_queue_overflow;
volatile uint8_t app_route, app_link_up, app_ble_connected, app_idle;

enum
{
    ROUTE_NONE = 0,
    ROUTE_USB = 1,
    ROUTE_LINK = 2
};

static const uint8_t keymap[V1_KEYS] = V1_KEYMAP;
static const uint8_t key_source[V1_KEYS] = V1_KEY_SOURCE;
static const uint8_t key_rapid[V1_KEYS] = V1_KEY_RAPID;
/* The ADC table: which key is on each mux input. Starts from v1_config.h and
 * can be relearned live with the console's 'm' command (until the next reset).
 */
static uint8_t key_of_channel[TMR_CHANNELS] = V1_KEY_OF_CHANNEL;
static int8_t channel_of_key[V1_KEYS];

static ke_t ke;
static enc_t enc;
static hid_cq_t cq;
static tmr_fast_cfg_t fast_cfg;
static uint8_t tmr_ok;
static uint32_t tmr_sums[TMR_CHANNELS];
static int32_t chan_uv[TMR_CHANNELS];         /* latest reading of every input */
/* ADC sum -> microvolts as one 32x32->64 multiply and a shift (no division in
 * the 8K scan). uv = sum * uv_scale >> 16, uv_scale = VDDA uV * 65536 /
 * (16383 * samples). Set by SetScale() whenever VDDA or the sample count changes.
 */
static uint32_t uv_scale;
volatile uint32_t app_matrix_us, app_logic_us;
static tmr_status_t st_status[TMR_CHANNELS];  /* power-up / 't' self-test result */
static uint16_t st_rest_mv[TMR_CHANNELS];
static uint32_t key_down_ms[V1_KEYS];
static int32_t key_peak_mv[V1_KEYS];

/* Console */
#define EV_QUEUE 32U
enum
{
    EV_KEY = 1,
    EV_ENC = 2,
    EV_DROP = 3,
    EV_LEARN = 4
};
typedef struct
{
    uint8_t type, key, down, src;
    int16_t mv, act;
    uint16_t held_ms;
} ev_t;
static ev_t evq[EV_QUEUE];
static uint8_t ev_head, ev_tail;
static uint32_t con_open_seen;
static uint8_t con_raw;
/* Text from the nRF (LINK_T_LOG). Lines starting with '~' are its periodic
 * status and only show while 'n' is on; every other line (events) always shows.
 */
static char nrf_line[96];
static uint32_t nrf_line_len;
static uint8_t con_nrf;
static uint32_t con_raw_ms;

/* Wiring learn mode ('m') */
static uint8_t learning, learn_idx;
static int8_t learn_cand = -1;
static uint16_t learn_used;
static int32_t learn_rest_uv[TMR_CHANNELS];
static int8_t learn_map[V1_KEYS]; /* channel per key, -2 = keep the old one */

/* Scheduling */
static uint32_t last_scan_us;
static uint32_t last_activity_ms;

/* Reports */
static uint8_t report_now[HID_KBD_REPORT_LEN]; /* current key state */
static uint16_t suppressed;                    /* keys ignored until released */

/* USB path: a short queue so a press and its release are both delivered even
 * if the endpoint is busy for a moment.
 */
#define USB_QUEUE 16U
static uint8_t usb_queue[USB_QUEUE][HID_KBD_REPORT_LEN];
static uint8_t usb_head, usb_tail;
static uint8_t usb_queued[HID_KBD_REPORT_LEN]; /* last report put in the queue */
static uint8_t usb_sync;                       /* send "all up" first */
static uint32_t usb_epoch_seen = 0xFFFFFFFFU;
static uint32_t usb_config_ms;
static uint8_t usb_numlock_done;

/* Wireless path */
static link_rx_t link_rx;
static uint8_t link_sent[HID_KBD_REPORT_LEN];
static uint8_t link_sync, link_leds, link_leds_known, link_numlock_done;
static uint32_t link_status_ms, link_heartbeat_ms;

/* Button */
static uint8_t button_raw, button_down;
static uint32_t button_changed_ms, button_pressed_ms;

/* ---------------------------------------------------------------------------- */

static uint32_t NowMs(void)
{
    return HAL_GetTick();
}

/* Console text. Formatted into a short buffer and queued on the USB serial
 * port; nothing happens while no terminal has the port open.
 */
static void Con_Printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void Con_Printf(const char *fmt, ...)
{
    if (!Cdc_TerminalOpen())
        return;
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n > 0)
        (void)Cdc_Write(buf, (uint32_t)(n < (int)sizeof buf ? n : (int)sizeof buf - 1));
}

static void InitInputPin(GPIO_TypeDef *port, uint16_t pin)
{
    GPIO_InitTypeDef g = {0};
    g.Pin = pin;
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(port, &g);
}

static uint8_t PinLow(GPIO_TypeDef *port, uint16_t pin)
{
    return (port->IDR & pin) == 0U;
}

static ke_params_t EngineParams(void)
{
    ke_params_t p;
    static const int16_t curve[KE_CURVE_POINTS] = V1_TMR_CURVE;
    memset(&p, 0, sizeof p);
    p.press_mv = V1_TMR_PRESS_MV;
    p.release_mv = V1_TMR_RELEASE_MV;
    p.learn_min_mv = V1_TMR_LEARN_MIN_MV;
    p.learn_max_mv = V1_TMR_LEARN_MAX_MV;
    p.actuation_permille = V1_TMR_ACTUATION_PERMILLE;
    p.hysteresis_permille = V1_TMR_HYSTERESIS_PERMILLE;
    p.min_actuation_mv = V1_TMR_MIN_ACTUATION_MV;
    p.rt_press_mv = V1_TMR_RT_PRESS_MV;
    p.rt_release_mv = V1_TMR_RT_RELEASE_MV;
    p.rt_rest_mv = V1_TMR_RT_REST_MV;
    p.drift_window_mv = V1_TMR_DRIFT_WINDOW_MV;
    p.drift_div = V1_TMR_DRIFT_DIV;
    p.eager_press = V1_MATRIX_EAGER_PRESS;
    p.debounce_us = V1_MATRIX_DEBOUNCE_US;
    memcpy(p.curve, curve, sizeof curve);
    return p;
}

static void SetScale(void)
{
    uint32_t samples = fast_cfg.samples ? fast_cfg.samples : 1U;
    uv_scale = (uint32_t)(((uint64_t)app_vdda_mv * 1000U * 65536U + (16383U * samples) / 2U) /
                          (16383U * (uint64_t)samples));
}

static inline int32_t SumToUv(uint32_t sum)
{
    return (int32_t)(((uint64_t)sum * uv_scale + 32768U) >> 16);
}

/* Rest voltage of every channel, averaged over V1_TMR_REST_SCANS fast scans. */
static void MeasureRest(int32_t rest_uv[TMR_CHANNELS])
{
    uint32_t total[TMR_CHANNELS] = {0};
    TmrHw_FastPrime(0, 20);
    for (uint32_t s = 0; s < V1_TMR_REST_SCANS; s++)
    {
        (void)TmrHw_FastScan(&fast_cfg, 0, tmr_sums, NULL);
        for (uint32_t c = 0; c < TMR_CHANNELS; c++)
            total[c] += tmr_sums[c];
    }
    for (uint32_t c = 0; c < TMR_CHANNELS; c++)
        rest_uv[c] = TmrA_CodesToUv(total[c], V1_TMR_REST_SCANS * fast_cfg.samples, app_vdda_mv);
}

/* Re-zero every magnetic key (SW3). forget = also drop the learned travel. */
static void Rezero(uint8_t forget)
{
    if (!tmr_ok)
        return;
    int32_t rest_uv[TMR_CHANNELS];
    MeasureRest(rest_uv);
    if (forget)
        KE_ForgetTravel(&ke);
    for (uint32_t k = 0; k < V1_KEYS; k++)
    {
        int8_t c = channel_of_key[k];
        if (c >= 0 && (app_tmr_usable_mask & (1U << (uint32_t)c)))
        {
            KE_SetRest(&ke, k, rest_uv[c]);
        }
        else
        {
            /* No usable sensor (any more): the magnetic side must not keep an
             * old reading, or a key that was down could stay down.
             */
            ke.k[k].tmr_valid = 0;
            ke.k[k].tmr_down = 0;
        }
    }
    TmrHw_FastPrime(0, 0);
}

/* Rebuild channel_of_key from key_of_channel. */
static void BuildChannelMap(void)
{
    for (uint32_t k = 0; k < V1_KEYS; k++)
        channel_of_key[k] = -1;
    for (uint32_t c = 0; c < TMR_CHANNELS; c++)
    {
        uint8_t key = key_of_channel[c];
        if (key >= 1U && key <= V1_KEYS)
            channel_of_key[key - 1U] = (int8_t)c;
    }
}

/* Self-test every mux input: a floating input follows PC4's pull-up and
 * pull-down, a sensor output holds its own voltage. Blocking, about 100 ms.
 */
static void SelfTest(void)
{
    app_tmr_usable_mask = 0;
    if (!tmr_ok)
        return;
    app_vdda_mv = TmrHw_ReadVddaMv();
    for (uint32_t c = 0; c < TMR_CHANNELS; c++)
    {
        uint32_t up, down;
        TmrHw_PullProbe(c, &up, &down);
        TmrHw_Select(c);
        TmrHw_WaitUs(TMR_MUX_SETTLE_US);
        uint32_t rest = TmrHw_ReadSum(8U);
        uint32_t rest_mv = (uint32_t)TmrA_CodesToUv(rest, 8, app_vdda_mv) / 1000U;
        tmr_status_t st = TmrA_Classify(app_vdda_mv,
                                        (uint32_t)TmrA_CodesToUv(up, 1, app_vdda_mv) / 1000U,
                                        (uint32_t)TmrA_CodesToUv(down, 1, app_vdda_mv) / 1000U,
                                        rest_mv);
        st_status[c] = st;
        st_rest_mv[c] = (uint16_t)rest_mv;
        if (TmrA_StatusUsable(st))
            app_tmr_usable_mask |= (uint16_t)(1U << c);
    }
    SetScale();
    /* TmrHw_ReadVddaMv and the probe leave the channel at the slow 68-cycle
     * sampling of the self-test; put the fast-scan setting back.
     */
    if (fast_cfg.samples)
        TmrHw_FastSetSampling(fast_cfg.sampling);
    TmrHw_FastPrime(0, 0);
}

/* Give every key its configured source again, then resolve AUTO from the
 * self-test. So a re-test ('t') or a relearned table can change a key between
 * mechanical-only and either.
 */
static void ResolveSources(void)
{
    for (uint32_t k = 0; k < V1_KEYS; k++)
    {
        uint8_t src = key_source[k];
#if !V1_ENABLE_MATRIX
        if (src == KE_SRC_AUTO)
            src = KE_SRC_TMR;
#endif
        ke.k[k].source = src;
        int8_t c = channel_of_key[k];
        uint8_t usable = tmr_ok && c >= 0 && (app_tmr_usable_mask & (1U << (uint32_t)c));
        KE_ResolveAuto(&ke, k, usable);
    }
}

/* Power-up: ADC start, self-test, sources, rest voltages. */
static void TmrStart(void)
{
    BuildChannelMap();
    tmr_ok = 0;
    app_tmr_usable_mask = 0;
#if V1_ENABLE_TMR
    app_tmr_init_error = TmrHw_Init();
    if (app_tmr_init_error == 0U)
        app_vdda_mv = TmrHw_ReadVddaMv();
    if (app_tmr_init_error == 0U && app_vdda_mv > 2500U && app_vdda_mv < 3700U)
    {
        tmr_ok = 1;
        fast_cfg.sampling = V1_TMR_SAMPLING;
        fast_cfg.samples = V1_TMR_SAMPLES;
        fast_cfg.prewait_cycles = V1_TMR_PREWAIT_CYCLES;
        SelfTest();
        SetScale();
        TmrHw_FastBegin();
        TmrHw_FastSetSampling(fast_cfg.sampling);
    }
#endif
    ResolveSources();
    Rezero(0);
}

void App_Init(void)
{
    ke_params_t p = EngineParams();
    KE_Init(&ke, &p, V1_KEYS, key_source, key_rapid);
    Enc_Init(&enc, V1_ENC_STEPS_PER_DETENT, V1_ENC_REVERSE, V1_ENC_SW_DEBOUNCE_US);
    Hid_CqInit(&cq);
    Hid_KbdClear(report_now);
    Link_RxInit(&link_rx);

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    Matrix_GpioInit();
    InitInputPin(V1_ENC_A_PORT, V1_ENC_A_PIN);
    InitInputPin(V1_ENC_B_PORT, V1_ENC_B_PIN);
    InitInputPin(V1_ENC_SW_PORT, V1_ENC_SW_PIN);
    InitInputPin(V1_BUTTON_PORT, V1_BUTTON_PIN);

    TmrStart();
#if V1_ENABLE_WIRELESS
    LinkUart_Init(V1_LINK_BAUD);
#endif
    last_scan_us = KeyClock_NowUs();
    last_activity_ms = NowMs();
    SysDiag_WatchdogStart(); /* from here a hang longer than 1 s resets the board */
}

/* ---- Scanning ---------------------------------------------------------------- */

static void Activity(void)
{
    last_activity_ms = NowMs();
    app_idle = 0;
}

static void EvPush(uint8_t type, uint8_t key, uint8_t down, uint8_t src, int32_t mv, int32_t act,
                   uint32_t held_ms)
{
    if (!Cdc_TerminalOpen())
        return;
    uint8_t next = (uint8_t)((ev_head + 1U) % EV_QUEUE);
    if (next == ev_tail)
        return; /* console is behind: drop the line, never the key */
    ev_t *e = &evq[ev_head];
    e->type = type;
    e->key = key;
    e->down = down;
    e->src = src;
    e->mv = (int16_t)mv;
    e->act = (int16_t)act;
    e->held_ms = (uint16_t)(held_ms > 65535U ? 65535U : held_ms);
    ev_head = next;
}

static void LearnScan(void);

static void Scan(uint32_t now_us)
{
#if V1_ENABLE_MATRIX
    uint16_t raw = Matrix_ReadRaw();
    app_matrix_us = KeyClock_NowUs() - now_us;
    for (uint32_t k = 0; k < V1_KEYS; k++)
        KE_UpdateMatrix(&ke, k, (uint8_t)((raw >> k) & 1U), now_us);
#endif
    if (tmr_ok)
    {
        app_tmr_scan_cycles = TmrHw_FastScan(&fast_cfg, 0, tmr_sums, NULL);
        for (uint32_t c = 0; c < TMR_CHANNELS; c++)
            chan_uv[c] = SumToUv(tmr_sums[c]);
        if (learning)
            LearnScan();
        for (uint32_t k = 0; k < V1_KEYS; k++)
        {
            int8_t c = channel_of_key[k];
            if (c >= 0)
                KE_UpdateTmr(&ke, k, chan_uv[(uint32_t)c]);
        }
    }

    uint16_t down_mask = 0;
    for (uint32_t k = 0; k < V1_KEYS; k++)
    {
        uint16_t bit = (uint16_t)(1U << k);
        if (ke.k[k].down && ke.k[k].dist_mv > key_peak_mv[k])
            key_peak_mv[k] = ke.k[k].dist_mv;
        if (KE_Resolve(&ke, k))
        {
            Activity();
            uint8_t down = ke.k[k].down;
            uint32_t now_ms = NowMs();
            uint8_t src = (uint8_t)((ke.k[k].mech_down ? 1U : 0U) |
                                    (ke.k[k].tmr_valid && ke.k[k].tmr_down ? 2U : 0U));
            if (down)
            {
                key_down_ms[k] = now_ms;
                key_peak_mv[k] = ke.k[k].dist_mv;
                EvPush(EV_KEY, (uint8_t)k, 1, src, ke.k[k].dist_mv, ke.k[k].act_mv, 0);
            }
            else
            {
                /* At release the sources are already up; report whether the
                 * sensor took part from how far it went.
                 */
                uint8_t was = (uint8_t)(ke.k[k].tmr_valid && key_peak_mv[k] >= ke.k[k].act_mv ? 2U : 1U);
                EvPush(EV_KEY, (uint8_t)k, 0, was, key_peak_mv[k], ke.k[k].act_mv,
                       now_ms - key_down_ms[k]);
            }
            if (learning)
            {
                /* No typing while learning; a mechanical press of the key being
                 * asked for means "no magnet here": keep its old sensor.
                 */
                if (down && k == learn_idx && ke.k[k].mech_down && learn_cand < 0)
                {
                    learn_map[k] = -2;
                    EvPush(EV_LEARN, (uint8_t)k, 0, 0, 0, 0, 0);
                    learn_idx++;
                }
            }
            else if (suppressed & bit)
            {
                if (!down)
                    suppressed &= (uint16_t)~bit; /* held across a switch, now let go */
            }
            else if (!Hid_KbdApply(report_now, keymap[k], down))
            {
                app_rollover_dropped++;
                EvPush(EV_DROP, (uint8_t)k, 1, 0, 0, 0, 0);
            }
        }
        if (ke.k[k].down)
            down_mask |= bit;
    }
    app_keys_down_mask = down_mask;

#if V1_ENABLE_ENCODER
    enc_turn_t t = Enc_Update(&enc, !PinLow(V1_ENC_A_PORT, V1_ENC_A_PIN),
                              !PinLow(V1_ENC_B_PORT, V1_ENC_B_PIN));
    if (t != ENC_EV_NONE)
    {
        Activity();
        (void)Hid_CqTap(&cq, t == ENC_EV_CW ? V1_ENC_CW_USAGE : V1_ENC_CCW_USAGE);
        EvPush(EV_ENC, t == ENC_EV_CW ? 1U : 2U, 0, 0, 0, 0, 0);
    }
    if (Enc_UpdateSwitch(&enc, PinLow(V1_ENC_SW_PORT, V1_ENC_SW_PIN), now_us))
    {
        Activity();
        (void)Hid_CqTap(&cq, V1_ENC_CLICK_USAGE);
        EvPush(EV_ENC, 3U, 0, 0, 0, 0, 0);
    }
#endif
}

/* ---- Outputs -------------------------------------------------------------------- */

/* Forget pending output and ignore the keys held right now until released. */
static void ResetOutputs(void)
{
    suppressed = app_keys_down_mask;
    Hid_KbdClear(report_now);
    Hid_KbdClear(usb_queued);
    usb_head = usb_tail = 0;
    usb_sync = 1;
    Hid_KbdClear(link_sent);
    link_sync = 1;
    Hid_CqInit(&cq);
}

static void LinkSend(uint8_t type, const uint8_t *payload, uint8_t len)
{
#if V1_ENABLE_WIRELESS
    uint8_t frame[LINK_MAX_FRAME];
    uint32_t n = Link_Encode(type, payload, len, frame);
    if (n)
        (void)LinkUart_Write(frame, n);
#else
    (void)type;
    (void)payload;
    (void)len;
#endif
}

static uint8_t LinkSendChecked(uint8_t type, const uint8_t *payload, uint8_t len)
{
#if V1_ENABLE_WIRELESS
    uint8_t frame[LINK_MAX_FRAME];
    uint32_t n = Link_Encode(type, payload, len, frame);
    return n ? LinkUart_Write(frame, n) : 0;
#else
    (void)type;
    (void)payload;
    (void)len;
    return 0;
#endif
}

/* Keyboard report as it goes over the link: with the host's Num Lock state
 * unknown, keypad digits and '.' become the top-row keys (see
 * V1_LINK_PLAIN_DIGITS). The report kept in link_sent stays untranslated.
 */
static void LinkKbdPayload(const uint8_t *in, uint8_t *out)
{
    memcpy(out, in, HID_KBD_REPORT_LEN);
#if V1_LINK_PLAIN_DIGITS
    if (link_leds_known)
        return;
    for (uint32_t i = 2; i < HID_KBD_REPORT_LEN; i++)
    {
        uint8_t u = out[i];
        if (u >= 0x59U && u <= 0x61U)
            out[i] = (uint8_t)(0x1EU + (u - 0x59U)); /* KP1-KP9 -> 1-9 */
        else if (u == 0x62U)
            out[i] = 0x27U; /* KP0 -> 0 */
        else if (u == 0x63U)
            out[i] = 0x37U; /* KP. -> . */
    }
#endif
}

static uint8_t LinkSendKbd(const uint8_t *report)
{
    uint8_t p[HID_KBD_REPORT_LEN];
    LinkKbdPayload(report, p);
    return LinkSendChecked(LINK_T_KBD, p, HID_KBD_REPORT_LEN);
}

static void LinkService(uint32_t now_ms)
{
#if V1_ENABLE_WIRELESS
    int32_t b;
    while ((b = LinkUart_Read()) >= 0)
    {
        if (!Link_RxFeed(&link_rx, (uint8_t)b))
            continue;
        if (link_rx.type == LINK_T_STATUS && link_rx.len >= 1U)
        {
            uint8_t connected = (link_rx.payload[0] & LINK_STATUS_CONNECTED) != 0U;
            if (connected && !app_ble_connected)
            {
                link_numlock_done = 0;
                link_leds_known = 0;
            }
            if (!app_link_up)
                Con_Printf("nRF link up\r\n");
            app_ble_connected = connected;
            app_link_up = 1;
            link_status_ms = now_ms;
        }
        else if (link_rx.type == LINK_T_LEDS && link_rx.len >= 1U)
        {
            link_leds = link_rx.payload[0];
            link_leds_known = 1;
        }
        else if (link_rx.type == LINK_T_LOG)
        {
            for (uint32_t i = 0; i < link_rx.len; i++)
            {
                char c = (char)link_rx.payload[i];
                if (c == '\n' || nrf_line_len >= sizeof nrf_line - 1U)
                {
                    nrf_line[nrf_line_len] = 0;
                    if (nrf_line_len && (nrf_line[0] != '~' || con_nrf))
                        Con_Printf("nRF: %s\r\n", nrf_line[0] == '~' ? nrf_line + 1 : nrf_line);
                    nrf_line_len = 0;
                    if (c == '\n')
                        continue;
                }
                if (c != '\r')
                    nrf_line[nrf_line_len++] = c;
            }
        }
    }
    if (app_link_up && (uint32_t)(now_ms - link_status_ms) > V1_LINK_TIMEOUT_MS)
    {
        app_link_up = 0;
        app_ble_connected = 0;
        Con_Printf("nRF link lost\r\n");
    }
    /* Heartbeat: tells the nRF the keyboard is alive and, while wireless is the
     * route, repeats the current state so a lost frame cannot leave a key stuck.
     */
    if ((uint32_t)(now_ms - link_heartbeat_ms) >= V1_LINK_HEARTBEAT_MS)
    {
        link_heartbeat_ms = now_ms;
        /* version, crashes since power-up, uptime in seconds, then the start of
         * the last-reset text: the one-way link's only way to report why the
         * board restarted when no console is open.
         */
        uint8_t hello[LINK_MAX_PAYLOAD] = {V1_VERSION_MAJOR, V1_VERSION_MINOR};
        uint32_t up = HAL_GetTick() / 1000U;
        uint32_t faults = SysDiag_FaultCount();
        hello[2] = (uint8_t)(faults > 255U ? 255U : faults);
        hello[3] = (uint8_t)(up & 0xFFU);
        hello[4] = (uint8_t)((up >> 8) & 0xFFU);
        const char *why = SysDiag_ResetText();
        uint32_t n = 5U;
        while (n < LINK_MAX_PAYLOAD && *why)
            hello[n++] = (uint8_t)*why++;
        LinkSend(LINK_T_HELLO, hello, (uint8_t)n);
        if (app_route == ROUTE_LINK)
            (void)LinkSendKbd(link_sent);
    }
#else
    (void)now_ms;
#endif
}

/* Puts a Num Lock press and release into the USB queue. */
static void UsbQueueNumLockTap(void)
{
    uint8_t r[HID_KBD_REPORT_LEN];
    for (uint32_t i = 0; i < 2U; i++)
    {
        uint8_t next = (uint8_t)((usb_head + 1U) % USB_QUEUE);
        if (next == usb_tail)
            return;
        memcpy(r, usb_queued, sizeof r);
        if (i == 0U)
            (void)Hid_KbdApply(r, HID_NUMLOCK_USAGE, 1);
        memcpy(usb_queue[usb_head], r, sizeof r);
        usb_head = next;
    }
}

static void UsbService(uint32_t now_ms)
{
    /* USB state changes in the USB interrupt: mask interrupts only while
     * checking it and starting a nonblocking transfer.
     */
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    if (!Keyboard_IsConfigured())
    {
        __set_PRIMASK(mask);
        return;
    }
    if (usb_epoch_seen != keyboard_epoch)
    {
        usb_epoch_seen = keyboard_epoch;
        usb_config_ms = now_ms;
        usb_numlock_done = 0;
        ResetOutputs();
    }
#if V1_AUTO_NUMLOCK
    /* Give the host time to send its lock state; only act if it did. */
    if (!usb_numlock_done && (uint32_t)(now_ms - usb_config_ms) > 300U)
    {
        usb_numlock_done = 1;
        if (Keyboard_HostLedsKnown() && !(Keyboard_HostLeds() & HID_LED_NUMLOCK))
            UsbQueueNumLockTap();
    }
#endif
    if (!Hid_KbdSame(report_now, usb_queued))
    {
        uint8_t next = (uint8_t)((usb_head + 1U) % USB_QUEUE);
        if (next == usb_tail)
        {
            /* A stalled host. Recover with all keys up rather than risk a stuck key. */
            app_usb_queue_overflow++;
            ResetOutputs();
        }
        else
        {
            memcpy(usb_queue[usb_head], report_now, HID_KBD_REPORT_LEN);
            memcpy(usb_queued, report_now, HID_KBD_REPORT_LEN);
            usb_head = next;
        }
    }
    if (usb_sync)
    {
        uint8_t zero[HID_KBD_REPORT_LEN] = {0};
        if (Keyboard_SendReport(zero))
            usb_sync = 0;
    }
    else if (usb_head != usb_tail)
    {
        if (Keyboard_SendReport(usb_queue[usb_tail]))
            usb_tail = (uint8_t)((usb_tail + 1U) % USB_QUEUE);
    }
    else
    {
        Keyboard_Idle();
    }
    uint16_t usage;
    if (Hid_CqPeek(&cq, &usage) && Consumer_SendReport(usage))
        Hid_CqPop(&cq);
    Cdc_Task();
    __set_PRIMASK(mask);
}

static void LinkOutput(uint32_t now_ms)
{
    (void)now_ms;
    if (link_sync)
    {
        uint8_t zero[HID_KBD_REPORT_LEN] = {0};
        if (!LinkSendChecked(LINK_T_KBD, zero, HID_KBD_REPORT_LEN))
            return;
        link_sync = 0;
    }
#if V1_AUTO_NUMLOCK
    if (!link_numlock_done && link_leds_known)
    {
        link_numlock_done = 1;
        if (!(link_leds & HID_LED_NUMLOCK))
        {
            uint8_t r[HID_KBD_REPORT_LEN];
            memcpy(r, link_sent, sizeof r);
            (void)Hid_KbdApply(r, HID_NUMLOCK_USAGE, 1);
            LinkSend(LINK_T_KBD, r, HID_KBD_REPORT_LEN);
            LinkSend(LINK_T_KBD, link_sent, HID_KBD_REPORT_LEN);
        }
    }
#endif
    if (!Hid_KbdSame(report_now, link_sent) && LinkSendKbd(report_now))
        memcpy(link_sent, report_now, HID_KBD_REPORT_LEN);
    uint16_t usage;
    if (Hid_CqPeek(&cq, &usage))
    {
        uint8_t p[2] = {(uint8_t)(usage & 0xFFU), (uint8_t)(usage >> 8)};
        if (LinkSendChecked(LINK_T_CONSUMER, p, 2))
            Hid_CqPop(&cq);
    }
}

/* Console 'w': send keys over the nRF link even while the PC has the USB port
 * configured. For bench tests: the board stays powered by the PC and the
 * console stays open, while the keys go through the wireless path. RAM only;
 * a reset turns it off.
 */
static uint8_t force_link;

static void Route(uint32_t now_ms)
{
    uint8_t route = ROUTE_NONE;
    if (V1_ENABLE_WIRELESS && force_link)
        route = ROUTE_LINK;
    else if (Keyboard_IsConfigured())
        route = ROUTE_USB;
    /* Two-way link (nRF pad 006 wired to PA3): wireless only while the nRF says
     * its dongle (or BLE host) answers. No word from the nRF at all: with
     * V1_LINK_ONE_WAY, send anyway, as on a one-wire setup.
     */
    else if (V1_ENABLE_WIRELESS &&
             ((app_link_up && app_ble_connected) || (V1_LINK_ONE_WAY && !app_link_up)))
        route = ROUTE_LINK;
    if (route != app_route)
    {
        /* Leaving wireless: tell the BLE host all keys are up. Leaving USB is
         * handled by the host itself (an unconfigured device has no keys down).
         */
        if (app_route == ROUTE_LINK)
        {
            uint8_t zero[HID_KBD_REPORT_LEN] = {0};
            LinkSend(LINK_T_KBD, zero, HID_KBD_REPORT_LEN);
        }
        app_route = route;
        static const char *const names[] = {"none (no host)", "USB", "wireless (nRF link)"};
        Con_Printf("route: %s\r\n", names[route]);
        ResetOutputs();
        Activity();
    }
    if (route == ROUTE_USB)
        UsbService(now_ms);
    else if (route == ROUTE_LINK)
    {
        LinkOutput(now_ms);
        if (force_link)
        {
            /* the console still runs over USB while the keys go to the link */
            uint32_t mask = __get_PRIMASK();
            __disable_irq();
            if (Keyboard_IsConfigured())
                Cdc_Task();
            __set_PRIMASK(mask);
        }
    }
    else
        Hid_CqInit(&cq); /* nowhere to send volume steps: drop them */
}

/* ---- Console ------------------------------------------------------------------------ */

static const char *UsageName(uint8_t u)
{
    static char other[8];
    static const char *const kp[] = {"KP1", "KP2", "KP3", "KP4", "KP5", "KP6", "KP7", "KP8",
                                     "KP9", "KP0", "KP."};
    if (u >= 0x59U && u <= 0x63U)
        return kp[u - 0x59U];
    switch (u)
    {
    case 0x00: return "(none)";
    case 0x28: return "Enter";
    case 0x29: return "Esc";
    case 0x2A: return "Backspace";
    case 0x2B: return "Tab";
    case 0x2C: return "Space";
    case 0x53: return "NumLock";
    case 0x54: return "KP/";
    case 0x55: return "KP*";
    case 0x56: return "KP-";
    case 0x57: return "KP+";
    case 0x58: return "KPEnter";
    default: break;
    }
    if (u >= 0x04U && u <= 0x1DU)
    {
        other[0] = (char)('a' + (u - 0x04U));
        other[1] = 0;
        return other;
    }
    (void)snprintf(other, sizeof other, "0x%02X", (unsigned)u);
    return other;
}

static const char *SourceName(uint8_t s)
{
    switch (s)
    {
    case KE_SRC_MATRIX: return "switch only";
    case KE_SRC_TMR: return "magnet only";
    case KE_SRC_EITHER: return "switch or magnet";
    case KE_SRC_AUTO: return "auto";
    default: return "off";
    }
}

static void PrintHelp(void)
{
    Con_Printf("commands: h help   k key table   t sensor self-test   s status\r\n"
               "          r live raw readings on/off   z re-zero (hands off)\r\n"
               "          f forget learned travel   m learn sensor wiring\r\n"
               "          p ADC speed and noise sweep (hands off)\r\n"
               "          w keys over the wireless link while on USB, on/off\r\n"
               "          n nRF status every 2 s on/off (its events always show)\r\n");
}

static void PrintKeys(void)
{
    Con_Printf("key  label      source            hole  rest    now   travel   press at\r\n");
    for (uint32_t k = 0; k < V1_KEYS; k++)
    {
        const ke_key_t *x = &ke.k[k];
        int8_t c = channel_of_key[k];
        char hole[8], rest[16], now[16], full[16];
        if (c >= 0)
            (void)snprintf(hole, sizeof hole, "%u", (unsigned)c + 1U);
        else
            (void)snprintf(hole, sizeof hole, "--");
        if (x->tmr_valid && c >= 0)
        {
            (void)snprintf(rest, sizeof rest, "%d", (int)(x->rest_uv / 1000));
            (void)snprintf(now, sizeof now, "%+d", (int)((chan_uv[(uint32_t)c] - x->rest_uv) / 1000));
        }
        else
        {
            (void)snprintf(rest, sizeof rest, "--");
            (void)snprintf(now, sizeof now, "--");
        }
        if (x->calibrated)
            (void)snprintf(full, sizeof full, "%d mV", (int)x->full_mv);
        else
            (void)snprintf(full, sizeof full, "not yet");
        Con_Printf("K%-3u %-10s %-17s %-5s %-7s %-5s %-8s %d mV%s\r\n", (unsigned)k + 1U,
                   UsageName(keymap[k]), SourceName(x->source), hole, rest, now, full,
                   (int)x->act_mv, x->rapid ? ", rapid trigger" : "");
    }
}

static void PrintSelfTest(void)
{
    if (!tmr_ok)
    {
        Con_Printf("TMR off (ADC start error %u, VDDA %u mV)\r\n", (unsigned)app_tmr_init_error,
                   (unsigned)app_vdda_mv);
        return;
    }
    Con_Printf("sensor self-test, VDDA %u mV (hole = number printed on the J8 adapter)\r\n",
               (unsigned)app_vdda_mv);
    uint32_t ok = 0;
    for (uint32_t c = 0; c < TMR_CHANNELS; c++)
    {
        char key[6];
        if (key_of_channel[c])
            (void)snprintf(key, sizeof key, "K%u", (unsigned)key_of_channel[c]);
        else
            (void)snprintf(key, sizeof key, "--");
        Con_Printf("  hole %-2u %-4s %-9s %4u mV  %s\r\n", (unsigned)c + 1U, key,
                   TmrA_StatusName(st_status[c]), (unsigned)st_rest_mv[c],
                   TmrA_StatusUsable(st_status[c]) ? "" : TmrA_StatusHint(st_status[c]));
        ok += TmrA_StatusUsable(st_status[c]) ? 1U : 0U;
    }
    Con_Printf("%u of 16 inputs have a working sensor\r\n", (unsigned)ok);
}

static void PrintStatus(void)
{
    static const char *const names[] = {"none (no host)", "USB", "wireless (nRF link)"};
    Con_Printf("firmware v%u.%u   route %s   nRF link %s%s   idle %s\r\n", (unsigned)V1_VERSION_MAJOR,
               (unsigned)V1_VERSION_MINOR, names[app_route], app_link_up ? "up" : "down",
               app_ble_connected ? " (BLE host connected)" : "", app_idle ? "yes" : "no");
    Con_Printf("scan: last %u us (matrix %u, TMR %u, logic %u), longest %u us, budget %u us\r\n",
               (unsigned)app_scan_last_us, (unsigned)app_matrix_us,
               (unsigned)(app_tmr_scan_cycles / (SystemCoreClock / 1000000U)),
               (unsigned)app_logic_us, (unsigned)app_scan_max_us, (unsigned)V1_SCAN_PERIOD_US);
    if (tmr_ok)
        Con_Printf("ADC: %u-cycle sampling, %u reading(s) per input, low-frequency trigger %s\r\n",
                   (unsigned)TmrHw_SamplingCycles(), (unsigned)fast_cfg.samples,
                   TmrHw_LowFreqTrigger() ? "on" : "off");
    Con_Printf("      %u scans, %u periods missed (%s)\r\n", (unsigned)app_scan_count,
               (unsigned)app_scan_late,
               app_scan_max_us < V1_SCAN_PERIOD_US ? "8K holds" : "TOO SLOW for 8K");
    Con_Printf("up %u s, last reset: %s, crashes since power-up: %u\r\n",
               (unsigned)(HAL_GetTick() / 1000U), SysDiag_ResetText(),
               (unsigned)SysDiag_FaultCount());
    Con_Printf("dropped: 7th key %u, USB queue %u, console text %u\r\n",
               (unsigned)app_rollover_dropped, (unsigned)app_usb_queue_overflow,
               (unsigned)Cdc_Dropped());
}

static void PrintBanner(void)
{
    Con_Printf("\r\n=== Keypad U5A5 v%u.%u console ===\r\n", (unsigned)V1_VERSION_MAJOR,
               (unsigned)V1_VERSION_MINOR);
    PrintStatus();
    PrintSelfTest();
    PrintKeys();
    PrintHelp();
    Con_Printf("Press keys: each press and release is listed here.\r\n");
}

static void PrintLearnPrompt(void)
{
    if (learn_idx < V1_KEYS)
        Con_Printf("press K%u (%s)   [n = skip, q = cancel]\r\n", (unsigned)learn_idx + 1U,
                   UsageName(keymap[learn_idx]));
}

static void LearnStart(void)
{
    if (!tmr_ok)
    {
        Con_Printf("TMR is off: nothing to learn\r\n");
        return;
    }
    Con_Printf("learn sensor wiring: hands off for a moment...\r\n");
    MeasureRest(learn_rest_uv);
    TmrHw_FastPrime(0, 0);
    learning = 1;
    learn_idx = 0;
    learn_cand = -1;
    learn_used = 0;
    for (uint32_t k = 0; k < V1_KEYS; k++)
        learn_map[k] = -2;
    ResetOutputs(); /* nothing types while learning */
    Con_Printf("Press each key once, all the way, in reading order: K1-K4 top row, then\r\n"
               "K5-K8, K9-K12, and K13-K15 on the bottom row (the encoder is not a key).\r\n"
               "A magnetic switch is matched to its sensor; a mechanical one keeps its\r\n"
               "old sensor and is skipped.\r\n");
    PrintLearnPrompt();
}

/* Runs every scan while learning: the unclaimed input that moved furthest
 * (over 200 mV) and then came back (under 60 mV) belongs to the key asked for.
 */
static void LearnScan(void)
{
    if (learn_idx >= V1_KEYS)
        return;
    if (learn_cand < 0)
    {
        int32_t best = 0;
        for (uint32_t c = 0; c < TMR_CHANNELS; c++)
        {
            if (learn_used & (1U << c))
                continue;
            int32_t d = chan_uv[c] - learn_rest_uv[c];
            d = (d < 0 ? -d : d) / 1000;
            if (d >= 200 && d > best)
            {
                best = d;
                learn_cand = (int8_t)c;
            }
        }
        return;
    }
    int32_t d = chan_uv[(uint32_t)learn_cand] - learn_rest_uv[(uint32_t)learn_cand];
    d = (d < 0 ? -d : d) / 1000;
    if (d < 60)
    {
        learn_map[learn_idx] = learn_cand;
        learn_used |= (uint16_t)(1U << (uint32_t)learn_cand);
        EvPush(EV_LEARN, learn_idx, 1, (uint8_t)learn_cand, 0, 0, 0);
        learn_idx++;
        learn_cand = -1;
    }
}

static void LearnFinish(uint8_t cancel)
{
    learning = 0;
    if (cancel)
    {
        Con_Printf("learn cancelled, wiring table unchanged\r\n");
        ResetOutputs();
        return;
    }
    uint8_t next[TMR_CHANNELS] = {0};
    for (uint32_t k = 0; k < V1_KEYS; k++)
        if (learn_map[k] >= 0)
            next[(uint32_t)learn_map[k]] = (uint8_t)(k + 1U);
    /* Skipped (mechanical) keys keep their old input unless a magnet claimed it. */
    for (uint32_t k = 0; k < V1_KEYS; k++)
    {
        int8_t old = channel_of_key[k];
        if (learn_map[k] == -2 && old >= 0 && next[(uint32_t)old] == 0U)
            next[(uint32_t)old] = (uint8_t)(k + 1U);
    }
    memcpy(key_of_channel, next, sizeof next);
    BuildChannelMap();
    ResolveSources();
    /* Rest from the start of the learn (hands off), not now: a key that was
     * just released may still be settling.
     */
    for (uint32_t k = 0; k < V1_KEYS; k++)
    {
        int8_t c = channel_of_key[k];
        if (c >= 0 && (app_tmr_usable_mask & (1U << (uint32_t)c)))
        {
            KE_SetRest(&ke, k, learn_rest_uv[(uint32_t)c]);
        }
        else
        {
            ke.k[k].tmr_valid = 0;
            ke.k[k].tmr_down = 0;
        }
    }
    ResetOutputs();
    Con_Printf("done. New table is active until reset. To keep it, put this line in\r\n"
               "firmware/Core/Inc/v1_config.h:\r\n#define V1_KEY_OF_CHANNEL {");
    for (uint32_t c = 0; c < TMR_CHANNELS; c++)
        Con_Printf("%u%s", (unsigned)key_of_channel[c], c + 1U < TMR_CHANNELS ? ", " : "}\r\n");
    PrintKeys();
}

static void PrintEvent(const ev_t *e)
{
    static const char *const how[] = {"", "switch", "magnet", "switch + magnet"};
    switch (e->type)
    {
    case EV_KEY:
    {
        if (learning)
            break; /* the old table is wrong while learning: do not confuse */
        int8_t c = channel_of_key[e->key];
        if (e->down && (e->src & 2U))
            Con_Printf("K%-2u DOWN %-9s %-15s hole %u, %d mV (presses at %d)\r\n",
                       (unsigned)e->key + 1U, UsageName(keymap[e->key]), how[e->src & 3U],
                       (unsigned)(c + 1), (int)e->mv, (int)e->act);
        else if (e->down)
            Con_Printf("K%-2u DOWN %-9s %s\r\n", (unsigned)e->key + 1U, UsageName(keymap[e->key]),
                       how[e->src & 3U]);
        else if (e->src & 2U)
            Con_Printf("K%-2u up   held %u ms, deepest %d mV\r\n", (unsigned)e->key + 1U,
                       (unsigned)e->held_ms, (int)e->mv);
        else
            Con_Printf("K%-2u up   held %u ms\r\n", (unsigned)e->key + 1U, (unsigned)e->held_ms);
        break;
    }
    case EV_ENC:
        Con_Printf("encoder %s\r\n", e->key == 1U ? "clockwise: volume up"
                                     : e->key == 2U ? "counter-clockwise: volume down"
                                                    : "click: mute");
        break;
    case EV_DROP:
        Con_Printf("K%u ignored: six keys already held\r\n", (unsigned)e->key + 1U);
        break;
    case EV_LEARN:
        if (e->down)
            Con_Printf("  K%u = hole %u\r\n", (unsigned)e->key + 1U, (unsigned)e->src + 1U);
        else
            Con_Printf("  K%u skipped (no magnet seen)\r\n", (unsigned)e->key + 1U);
        PrintLearnPrompt();
        break;
    default:
        break;
    }
}

static void RawLine(void)
{
    char line[192];
    int n = snprintf(line, sizeof line, "raw mV from rest:");
    for (uint32_t k = 0; k < V1_KEYS && n > 0 && n < (int)sizeof line; k++)
    {
        int8_t c = channel_of_key[k];
        if (c >= 0 && ke.k[k].tmr_valid)
            n += snprintf(line + n, sizeof line - (uint32_t)n, " K%u %+d", (unsigned)k + 1U,
                          (int)((chan_uv[(uint32_t)c] - ke.k[k].rest_uv) / 1000));
        else
            n += snprintf(line + n, sizeof line - (uint32_t)n, " K%u --", (unsigned)k + 1U);
    }
    Con_Printf("%s\r\n", line);
    uint16_t m = 0;
    for (uint32_t k = 0; k < V1_KEYS; k++)
        m |= (uint16_t)(ke.k[k].mech_raw ? 1U << k : 0U);
    Con_Printf("switch contacts closed:");
    if (!m)
        Con_Printf(" none");
    for (uint32_t k = 0; k < V1_KEYS; k++)
        if (m & (1U << k))
            Con_Printf(" K%u", (unsigned)k + 1U);
    Con_Printf("\r\n");
}

/* 'p': time one TMR scan and measure noise at several ADC settings, on the
 * real board. Each row: 300 scans, then the worst peak-to-peak spread of any
 * working input with the keys at rest. Restores the configured setting.
 */
static void PerfSweep(void)
{
    static const struct
    {
        uint32_t ll, cycles;
        uint8_t lft;
    } rows[] = {{LL_ADC_SAMPLINGTIME_5CYCLES, 5, 1},   {LL_ADC_SAMPLINGTIME_12CYCLES, 12, 1},
                {LL_ADC_SAMPLINGTIME_20CYCLES, 20, 1}, {LL_ADC_SAMPLINGTIME_68CYCLES, 68, 1},
                {LL_ADC_SAMPLINGTIME_5CYCLES, 5, 0},   {LL_ADC_SAMPLINGTIME_12CYCLES, 12, 0}};
    if (!tmr_ok)
    {
        Con_Printf("TMR off\r\n");
        return;
    }
    uint8_t lft_was = TmrHw_LowFreqTrigger();
    Con_Printf("ADC sweep, hands off the keys (16 inputs, 1 reading each):\r\n"
               "sampling  LF trigger  scan time  noise p-p (worst input)\r\n");
    tmr_fast_cfg_t c = fast_cfg;
    c.samples = 1;
    for (uint32_t r = 0; r < sizeof rows / sizeof rows[0]; r++)
    {
        SysDiag_WatchdogKick();
        if (TmrHw_LowFreqTrigger() != rows[r].lft)
            (void)TmrHw_SetLowFreqTrigger(rows[r].lft);
        TmrHw_FastSetSampling(rows[r].ll);
        c.sampling = rows[r].ll;
        TmrHw_FastPrime(0, 20);
        uint32_t lo[TMR_CHANNELS], hi[TMR_CHANNELS], cyc = 0, sums[TMR_CHANNELS];
        for (uint32_t ch = 0; ch < TMR_CHANNELS; ch++)
        {
            lo[ch] = 0xFFFFFFFFU;
            hi[ch] = 0;
        }
        for (uint32_t s = 0; s < 300U; s++)
        {
            cyc += TmrHw_FastScan(&c, 0, sums, NULL);
            for (uint32_t ch = 0; ch < TMR_CHANNELS; ch++)
            {
                if (sums[ch] < lo[ch])
                    lo[ch] = sums[ch];
                if (sums[ch] > hi[ch])
                    hi[ch] = sums[ch];
            }
        }
        uint32_t worst = 0;
        for (uint32_t ch = 0; ch < TMR_CHANNELS; ch++)
            if ((app_tmr_usable_mask & (1U << ch)) && hi[ch] - lo[ch] > worst)
                worst = hi[ch] - lo[ch];
        uint32_t ns = cyc / 300U * 1000U / (SystemCoreClock / 1000000U);
        uint32_t noise_uv = (uint32_t)(((uint64_t)worst * app_vdda_mv * 1000U) / 16383U);
        Con_Printf("  %3u cyc   %-3s         %3u.%u us   %u.%u mV\r\n", (unsigned)rows[r].cycles,
                   rows[r].lft ? "on" : "off", (unsigned)(ns / 1000U), (unsigned)(ns % 1000U / 100U),
                   (unsigned)(noise_uv / 1000U), (unsigned)(noise_uv % 1000U / 100U));
    }
    if (TmrHw_LowFreqTrigger() != lft_was)
        (void)TmrHw_SetLowFreqTrigger(lft_was);
    TmrHw_FastSetSampling(fast_cfg.sampling);
    TmrHw_FastPrime(0, 0);
    Con_Printf("now back to %u-cycle sampling, LF trigger %s. Paste this table to Claude.\r\n",
               (unsigned)TmrHw_SamplingCycles(), TmrHw_LowFreqTrigger() ? "on" : "off");
}

static void ConsoleService(uint32_t now_ms)
{
    if (!Cdc_TerminalOpen())
    {
        ev_head = ev_tail = 0;
        return;
    }
    if (Cdc_OpenCount() != con_open_seen)
    {
        con_open_seen = Cdc_OpenCount();
        PrintBanner();
    }
    int32_t ch;
    while ((ch = Cdc_GetChar()) >= 0)
    {
        Activity();
        if (learning)
        {
            if (ch == 'q' || ch == 'Q' || ch == 27)
                LearnFinish(1);
            else if ((ch == 'n' || ch == 'N') && learn_idx < V1_KEYS)
            {
                learn_map[learn_idx] = -2;
                Con_Printf("  K%u skipped\r\n", (unsigned)learn_idx + 1U);
                learn_idx++;
                learn_cand = -1;
                PrintLearnPrompt();
            }
            continue;
        }
        switch (ch)
        {
        case 'h':
        case 'H':
        case '?':
            PrintHelp();
            break;
        case 'k':
        case 'K':
            PrintKeys();
            break;
        case 's':
        case 'S':
            PrintStatus();
            app_scan_max_us = 0; /* so the next 's' shows the worst case since this one */
            break;
        case 't':
        case 'T':
            Con_Printf("self-test: hands off...\r\n");
            SelfTest();
            ResolveSources();
            Rezero(0);
            PrintSelfTest();
            break;
        case 'r':
        case 'R':
            con_raw = !con_raw;
            Con_Printf("live raw readings %s\r\n", con_raw ? "on (r again to stop)" : "off");
            break;
        case 'z':
        case 'Z':
            Rezero(0);
            Con_Printf("re-zeroed\r\n");
            break;
        case 'f':
        case 'F':
            Rezero(1);
            Con_Printf("learned travel forgotten: press each magnetic key fully once\r\n");
            break;
        case 'm':
        case 'M':
            LearnStart();
            break;
        case 'n':
        case 'N':
            con_nrf = (uint8_t)!con_nrf;
            Con_Printf("nRF status lines %s\r\n", con_nrf ? "on (n again to stop)" : "off");
            break;
        case 'w':
        case 'W':
            force_link = (uint8_t)!force_link;
            Con_Printf(force_link ? "keys now go over the nRF link (w again for USB)\r\n"
                                  : "keys back on USB\r\n");
            break;
        case 'p':
        case 'P':
            PerfSweep();
            app_scan_max_us = 0;
            break;
        default:
            break;
        }
        last_scan_us = KeyClock_NowUs(); /* commands may block for a while: no catch-up */
    }
    if (learning && learn_idx >= V1_KEYS && ev_head == ev_tail)
        LearnFinish(0);
    for (uint32_t i = 0; i < 4U && ev_tail != ev_head; i++)
    {
        PrintEvent(&evq[ev_tail]);
        ev_tail = (uint8_t)((ev_tail + 1U) % EV_QUEUE);
    }
    if (con_raw && (uint32_t)(now_ms - con_raw_ms) >= 250U)
    {
        con_raw_ms = now_ms;
        RawLine();
    }
}

/* ---- Button, LED, idle ------------------------------------------------------------- */

static void ButtonService(uint32_t now_ms)
{
    uint8_t raw = PinLow(V1_BUTTON_PORT, V1_BUTTON_PIN);
    if (raw != button_raw)
    {
        button_raw = raw;
        button_changed_ms = now_ms;
    }
    if (button_raw == button_down || (uint32_t)(now_ms - button_changed_ms) < 20U)
        return;
    button_down = button_raw;
    if (button_down)
    {
        button_pressed_ms = now_ms;
        return;
    }
    Activity();
    uint8_t forget = (uint32_t)(now_ms - button_pressed_ms) >= V1_BUTTON_LONG_MS;
    Rezero(forget);
    Con_Printf(forget ? "SW3: re-zeroed, learned travel forgotten\r\n" : "SW3: re-zeroed\r\n");
    last_scan_us = KeyClock_NowUs(); /* the re-zero took a while: no catch-up */
}

static void LedService(uint32_t now_ms)
{
    uint8_t on;
    if (app_keys_down_mask)
        on = 1;
    else if (app_route == ROUTE_USB)
        on = (now_ms / 500U) & 1U; /* slow blink */
    else if (app_route == ROUTE_LINK)
        on = (now_ms % 2000U) < 100U; /* short flash every 2 s */
    else
        on = (now_ms / 125U) & 1U; /* fast blink: no host */
    HAL_GPIO_WritePin(STATUS_LED_PORT, STATUS_LED_PIN, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

void App_Task(void)
{
    SysDiag_WatchdogKick();
    uint32_t now_us = KeyClock_NowUs();
    uint32_t period = app_idle ? V1_IDLE_SCAN_US : V1_SCAN_PERIOD_US;
    uint32_t elapsed = now_us - last_scan_us;
    if (elapsed >= period)
    {
        /* Keep the schedule's phase when late; never invent catch-up scans. */
        uint32_t periods = elapsed / period;
        app_scan_late += periods - 1U;
        last_scan_us += periods * period;
        app_scan_count++;
        Scan(now_us);
        uint32_t took = KeyClock_NowUs() - now_us;
        app_scan_last_us = took;
        uint32_t tmr_us = app_tmr_scan_cycles / (SystemCoreClock / 1000000U);
        app_logic_us = took > app_matrix_us + tmr_us ? took - app_matrix_us - tmr_us : 0U;
        if (took > app_scan_max_us)
            app_scan_max_us = took;
    }

    uint32_t now_ms = NowMs();
    LinkService(now_ms);
    Route(now_ms);
    ConsoleService(now_ms);
    ButtonService(now_ms);
    LedService(now_ms);

#if V1_ENABLE_IDLE
    if (!app_idle && !app_keys_down_mask && !button_down &&
        (uint32_t)(now_ms - last_activity_ms) >= V1_IDLE_AFTER_MS)
        app_idle = 1;
    if (app_idle)
        __WFI(); /* the 1 ms SysTick, USB and the UART wake it */
#endif
}
