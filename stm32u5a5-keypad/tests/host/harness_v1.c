/* PC tests of the v1 firmware's board-independent logic:
 *   key_engine.c  mechanical debounce, magnetic press/release, calibration,
 *                 drift, rapid trigger, AUTO/EITHER sources, travel curve
 *   encoder.c     quadrature decoding, bounce, detent alignment, switch
 *   hid_report.c  6-key report, modifiers, order, consumer tap queue
 *   link_proto.c  framing, CRC, resync after garbage and corruption
 *
 * Build (Linux/macOS):  tools/test-host-v1.sh
 * Build (Windows MSVC): tools/test-host.ps1 (runs this together with the others)
 * Returns 0 when everything passes; otherwise prints the failing line and
 * returns 1. Nothing here touches hardware.
 */
#include <stdio.h>
#include <string.h>

#include "encoder.h"
#include "hid_report.h"
#include "key_engine.h"
#include "link_proto.h"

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

/* Same values as v1_config.h, written out so the test does not depend on the
 * shipped settings changing.
 */
static ke_params_t Params(void)
{
    ke_params_t p;
    memset(&p, 0, sizeof p);
    p.press_mv = 150;
    p.release_mv = 100;
    p.learn_min_mv = 300;
    p.learn_max_mv = 1500;
    p.actuation_permille = 400;
    p.hysteresis_permille = 100;
    p.min_actuation_mv = 80;
    p.rt_press_mv = 60;
    p.rt_release_mv = 60;
    p.rt_rest_mv = 40;
    p.drift_window_mv = 30;
    p.drift_div = 8192;
    p.eager_press = 1;
    p.debounce_us = 10000;
    for (int i = 0; i < 9; i++)
        p.curve[i] = (int16_t)(i * 125);
    return p;
}

#define REST_UV 1650000 /* half of 3.3 V, like the bench sensors */

/* Feed one magnetic reading `mv` below rest and resolve the key. */
static void Tmr(ke_t *e, uint32_t key, int32_t mv_below_rest)
{
    KE_UpdateTmr(e, key, REST_UV - mv_below_rest * 1000);
    (void)KE_Resolve(e, key);
}

static void TestMechanical(void)
{
    ke_params_t p = Params();
    uint8_t src[1] = {KE_SRC_MATRIX};
    ke_t e;
    KE_Init(&e, &p, 1, src, NULL);
    uint32_t t = 0;

    KE_UpdateMatrix(&e, 0, 1, t);
    CHECK(KE_Resolve(&e, 0) == 1 && e.k[0].down == 1); /* eager press */
    /* Bounce while held must not release. */
    for (int i = 0; i < 20; i++)
    {
        t += 125;
        KE_UpdateMatrix(&e, 0, (uint8_t)(i & 1), t);
        (void)KE_Resolve(&e, 0);
        CHECK(e.k[0].down == 1);
    }
    /* Open for 9.875 ms: still down; at 10 ms: up. */
    t += 125;
    uint32_t open_at = t;
    KE_UpdateMatrix(&e, 0, 0, t);
    while (t - open_at < 9875)
    {
        t += 125;
        KE_UpdateMatrix(&e, 0, 0, t);
        (void)KE_Resolve(&e, 0);
        CHECK(e.k[0].down == 1);
    }
    t += 125;
    KE_UpdateMatrix(&e, 0, 0, t);
    CHECK(KE_Resolve(&e, 0) == 1 && e.k[0].down == 0);

    /* Non-eager: a press also needs 10 ms closed. */
    p.eager_press = 0;
    KE_Init(&e, &p, 1, src, NULL);
    t = 0;
    KE_UpdateMatrix(&e, 0, 1, t);
    CHECK(KE_Resolve(&e, 0) == 0);
    t += 10000;
    KE_UpdateMatrix(&e, 0, 1, t);
    CHECK(KE_Resolve(&e, 0) == 1);

    /* Microsecond clock wrap-around. */
    p.eager_press = 1;
    KE_Init(&e, &p, 1, src, NULL);
    t = 0xFFFFF000U;
    KE_UpdateMatrix(&e, 0, 1, t);
    (void)KE_Resolve(&e, 0);
    KE_UpdateMatrix(&e, 0, 0, t + 125);
    KE_UpdateMatrix(&e, 0, 0, t + 125 + 10000); /* wraps past zero */
    CHECK(KE_Resolve(&e, 0) == 1 && e.k[0].down == 0);
}

static void TestMagneticUncalibrated(void)
{
    ke_params_t p = Params();
    uint8_t src[1] = {KE_SRC_TMR};
    ke_t e;
    KE_Init(&e, &p, 1, src, NULL);
    /* No rest yet: readings are ignored. */
    Tmr(&e, 0, 500);
    CHECK(e.k[0].down == 0);
    KE_SetRest(&e, 0, REST_UV);
    Tmr(&e, 0, 149);
    CHECK(e.k[0].down == 0);
    Tmr(&e, 0, 150);
    CHECK(e.k[0].down == 1);
    Tmr(&e, 0, 101); /* between release and press: stays down */
    CHECK(e.k[0].down == 1);
    Tmr(&e, 0, 99);
    CHECK(e.k[0].down == 0);
    /* Opposite magnet polarity works the same way. */
    KE_UpdateTmr(&e, 0, REST_UV + 200000);
    (void)KE_Resolve(&e, 0);
    CHECK(e.k[0].down == 1);
    KE_UpdateTmr(&e, 0, REST_UV);
    (void)KE_Resolve(&e, 0);
    CHECK(e.k[0].down == 0);
}

static void TestCalibration(void)
{
    ke_params_t p = Params();
    uint8_t src[1] = {KE_SRC_TMR};
    ke_t e;
    KE_Init(&e, &p, 1, src, NULL);
    KE_SetRest(&e, 0, REST_UV);
    CHECK(e.k[0].calibrated == 0);
    /* A 290 mV press is below learn_min: not calibrated. */
    Tmr(&e, 0, 290);
    Tmr(&e, 0, 0);
    CHECK(e.k[0].calibrated == 0);
    /* A full 500 mV press: actuation 40 % = 200 mV, release 30 % = 150 mV. */
    for (int mv = 0; mv <= 500; mv += 10)
        Tmr(&e, 0, mv);
    for (int mv = 500; mv >= 0; mv -= 10)
        Tmr(&e, 0, mv);
    CHECK(e.k[0].calibrated == 1);
    CHECK(e.k[0].full_mv == 500);
    CHECK(e.k[0].act_mv == 200);
    CHECK(e.k[0].rel_mv == 150);
    Tmr(&e, 0, 199);
    CHECK(e.k[0].down == 0);
    Tmr(&e, 0, 200);
    CHECK(e.k[0].down == 1);
    CHECK(e.k[0].travel_permille == 400);
    Tmr(&e, 0, 151);
    CHECK(e.k[0].down == 1);
    Tmr(&e, 0, 149);
    CHECK(e.k[0].down == 0);
    /* A glitch beyond learn_max is not learned. */
    Tmr(&e, 0, 1600);
    CHECK(e.k[0].full_mv == 500);
    Tmr(&e, 0, 0);
    /* A small learned travel never actuates under min_actuation_mv. */
    KE_ForgetTravel(&e);
    CHECK(e.k[0].calibrated == 0 && e.k[0].act_mv == 150);
    p.actuation_permille = 100;
    KE_Init(&e, &p, 1, src, NULL);
    KE_SetRest(&e, 0, REST_UV);
    Tmr(&e, 0, 400);
    Tmr(&e, 0, 0);
    CHECK(e.k[0].act_mv == 80); /* 10 % of 400 = 40, raised to 80 */
    CHECK(e.k[0].rel_mv == 40); /* the 40 mV hysteresis moves up with it */
}

static void TestCurve(void)
{
    int16_t lin[9] = {0, 125, 250, 375, 500, 625, 750, 875, 1000};
    CHECK(KE_Curve(lin, 0) == 0);
    CHECK(KE_Curve(lin, 400) == 400);
    CHECK(KE_Curve(lin, 1000) == 1000);
    CHECK(KE_Curve(lin, 2000) == 1000);
    /* A curve where the first half of the signal covers 80 % of the travel. */
    int16_t bent[9] = {0, 200, 400, 600, 800, 850, 900, 950, 1000};
    CHECK(KE_Curve(bent, 250) == 400);
    CHECK(KE_Curve(bent, 750) == 900);
    /* Calibrated actuation goes through the inverse curve: on this curve 40 %
     * travel is reached at 25 % of the signal, so 125 mV of a 500 mV swing.
     */
    ke_params_t p = Params();
    memcpy(p.curve, bent, sizeof bent);
    uint8_t src[1] = {KE_SRC_TMR};
    ke_t e;
    KE_Init(&e, &p, 1, src, NULL);
    KE_SetRest(&e, 0, REST_UV);
    Tmr(&e, 0, 500);
    Tmr(&e, 0, 0);
    CHECK(e.k[0].act_mv == 125);
    CHECK(e.k[0].rel_mv == 93); /* 30 % travel = 18.75 % signal = 93 mV */
}

static void TestDrift(void)
{
    ke_params_t p = Params();
    p.drift_div = 64;
    uint8_t src[1] = {KE_SRC_TMR};
    ke_t e;
    KE_Init(&e, &p, 1, src, NULL);
    KE_SetRest(&e, 0, REST_UV);
    /* The sensor drifts 20 mV lower; rest follows. */
    for (int i = 0; i < 2000; i++)
        Tmr(&e, 0, 20);
    CHECK(e.k[0].rest_uv < REST_UV - 19000 && e.k[0].rest_uv >= REST_UV - 20000);
    /* A held key does not drag the rest point along. */
    int32_t before = e.k[0].rest_uv;
    for (int i = 0; i < 2000; i++)
        Tmr(&e, 0, 20 + 300);
    CHECK(e.k[0].rest_uv == before);
    CHECK(e.k[0].down == 1);
    /* Very slow drift (under drift_div uV per step) still accumulates. */
    p.drift_div = 8192;
    KE_Init(&e, &p, 1, src, NULL);
    KE_SetRest(&e, 0, REST_UV);
    for (int i = 0; i < 9000; i++)
    {
        KE_UpdateTmr(&e, 0, REST_UV - 5000);
        (void)KE_Resolve(&e, 0);
    }
    CHECK(e.k[0].rest_uv < REST_UV);
}

static void TestRapidTrigger(void)
{
    ke_params_t p = Params();
    uint8_t src[1] = {KE_SRC_TMR}, rapid[1] = {1};
    ke_t e;
    KE_Init(&e, &p, 1, src, rapid);
    KE_SetRest(&e, 0, REST_UV);
    Tmr(&e, 0, 150);
    CHECK(e.k[0].down == 1);
    Tmr(&e, 0, 400); /* deeper */
    Tmr(&e, 0, 341); /* backed off 59 mV: still down */
    CHECK(e.k[0].down == 1);
    Tmr(&e, 0, 340); /* 60 mV: up, while still far from rest */
    CHECK(e.k[0].down == 0);
    Tmr(&e, 0, 300); /* keep lifting: valley follows */
    Tmr(&e, 0, 359); /* 59 mV deeper than the valley */
    CHECK(e.k[0].down == 0);
    Tmr(&e, 0, 360); /* 60 mV: down again, no need to go back to rest */
    CHECK(e.k[0].down == 1);
    /* Lifting all the way: up, then fully reset below rt_rest. */
    Tmr(&e, 0, 30);
    CHECK(e.k[0].down == 0);
    CHECK(e.k[0].rt_armed == 0);
    /* Fully released: the normal actuation point applies again. The 400 mV
     * press calibrated the key, so that is now 40 % of 400 = 160 mV.
     */
    CHECK(e.k[0].calibrated == 1 && e.k[0].act_mv == 160);
    Tmr(&e, 0, 159);
    CHECK(e.k[0].down == 0);
    Tmr(&e, 0, 160);
    CHECK(e.k[0].down == 1);
}

static void TestSources(void)
{
    ke_params_t p = Params();
    uint8_t src[4] = {KE_SRC_AUTO, KE_SRC_AUTO, KE_SRC_TMR, KE_SRC_NONE};
    ke_t e;
    KE_Init(&e, &p, 4, src, NULL);
    KE_ResolveAuto(&e, 0, 1); /* sensor fine -> EITHER */
    KE_ResolveAuto(&e, 1, 0); /* sensor open -> MATRIX */
    KE_ResolveAuto(&e, 2, 0); /* forced TMR but open -> MATRIX, never dead */
    KE_ResolveAuto(&e, 3, 1);
    CHECK(e.k[0].source == KE_SRC_EITHER);
    CHECK(e.k[1].source == KE_SRC_MATRIX);
    CHECK(e.k[2].source == KE_SRC_MATRIX);
    CHECK(e.k[3].source == KE_SRC_NONE);
    for (uint32_t i = 0; i < 4; i++)
        KE_SetRest(&e, i, REST_UV);
    /* EITHER: a mechanical switch (no magnet) works... */
    KE_UpdateMatrix(&e, 0, 1, 0);
    CHECK(KE_Resolve(&e, 0) == 1);
    KE_UpdateMatrix(&e, 0, 0, 125);
    KE_UpdateMatrix(&e, 0, 0, 20000);
    CHECK(KE_Resolve(&e, 0) == 1 && e.k[0].down == 0);
    /* ...and so does a magnetic switch (no contact). */
    Tmr(&e, 0, 200);
    CHECK(e.k[0].down == 1);
    Tmr(&e, 0, 0);
    CHECK(e.k[0].down == 0);
    /* MATRIX ignores the sensor. */
    Tmr(&e, 1, 400);
    CHECK(e.k[1].down == 0);
    /* NONE never presses. */
    KE_UpdateMatrix(&e, 3, 1, 0);
    Tmr(&e, 3, 400);
    CHECK(e.k[3].down == 0);
}

static int Turn(enc_t *e, const uint8_t (*seq)[2], int n)
{
    int cw = 0, ccw = 0;
    for (int i = 0; i < n; i++)
    {
        enc_turn_t t = Enc_Update(e, seq[i][0], seq[i][1]);
        cw += t == ENC_EV_CW;
        ccw += t == ENC_EV_CCW;
    }
    return cw - ccw * 100;
}

static void TestEncoder(void)
{
    enc_t e;
    /* Detent at 11 (both pulled up), the usual EC11 rest position. */
    static const uint8_t cw[5][2] = {{1, 1}, {1, 0}, {0, 0}, {0, 1}, {1, 1}};
    static const uint8_t ccw[5][2] = {{1, 1}, {0, 1}, {0, 0}, {1, 0}, {1, 1}};
    /* The first sample only sets the start state, so 11 -> 10 -> 00 -> 01 -> 11
     * is one clockwise detent (A leads B), and the reverse is counter-clockwise.
     * If the real encoder turns the other way, V1_ENC_REVERSE flips it.
     */
    Enc_Init(&e, 4, 0, 5000);
    int a = Turn(&e, cw, 5);
    int b = Turn(&e, ccw + 1, 4);
    CHECK(a == 1);
    CHECK(b == -100);
    /* Reverse swaps them. */
    Enc_Init(&e, 4, 1, 5000);
    CHECK(Turn(&e, cw, 5) == -100);
    /* Bounce on one contact while turning: still exactly one detent. */
    static const uint8_t bouncy[9][2] = {{1, 0}, {1, 1}, {1, 0}, {1, 1}, {1, 0},
                                         {0, 0}, {0, 1}, {0, 0}, {0, 1}};
    Enc_Init(&e, 4, 0, 5000);
    (void)Enc_Update(&e, 1, 1);
    int bounced = Turn(&e, bouncy, 9) + Turn(&e, cw + 4, 1);
    CHECK(bounced == a);
    /* A half turn that springs back to the detent gives nothing, and does not
     * leave a partial count that would fire early next time.
     */
    static const uint8_t half[4][2] = {{1, 0}, {0, 0}, {1, 0}, {1, 1}};
    Enc_Init(&e, 4, 0, 5000);
    (void)Enc_Update(&e, 1, 1);
    CHECK(Turn(&e, half, 4) == 0);
    CHECK(e.acc == 0);
    CHECK(Turn(&e, cw + 1, 4) == a);
    /* An illegal two-bit jump is ignored. */
    Enc_Init(&e, 4, 0, 5000);
    (void)Enc_Update(&e, 1, 1);
    CHECK(Enc_Update(&e, 0, 0) == ENC_EV_NONE && e.acc == 0);
    /* Switch: 5 ms debounce, one event per press. */
    Enc_Init(&e, 4, 0, 5000);
    CHECK(Enc_UpdateSwitch(&e, 1, 0) == 0);
    CHECK(Enc_UpdateSwitch(&e, 0, 1000) == 0); /* bounce */
    CHECK(Enc_UpdateSwitch(&e, 1, 2000) == 0);
    CHECK(Enc_UpdateSwitch(&e, 1, 6999) == 0);
    CHECK(Enc_UpdateSwitch(&e, 1, 7000) == 1);
    CHECK(Enc_UpdateSwitch(&e, 1, 9000) == 0);
    CHECK(Enc_UpdateSwitch(&e, 0, 10000) == 0);
    CHECK(Enc_UpdateSwitch(&e, 0, 15000) == 0); /* release is not an event */
    CHECK(Enc_UpdateSwitch(&e, 1, 16000) == 0);
    CHECK(Enc_UpdateSwitch(&e, 1, 21000) == 1);
}

static void TestHid(void)
{
    uint8_t r[8];
    Hid_KbdClear(r);
    CHECK(Hid_KbdApply(r, 0x5F, 1) && r[2] == 0x5F);
    CHECK(Hid_KbdApply(r, 0x60, 1) && r[3] == 0x60);
    CHECK(Hid_KbdApply(r, 0x5F, 1) && r[4] == 0); /* no duplicate */
    CHECK(Hid_KbdApply(r, 0xE1, 1) && r[0] == 0x02); /* left shift */
    CHECK(Hid_KbdApply(r, 0x5F, 0) && r[2] == 0x60 && r[3] == 0); /* order kept */
    for (uint8_t u = 0x04; u < 0x09; u++)
        CHECK(Hid_KbdApply(r, u, 1));
    CHECK(Hid_KbdApply(r, 0x09, 1) == 0); /* seventh key dropped */
    CHECK(Hid_KbdApply(r, 0xE1, 0) && r[0] == 0);
    uint8_t z[8] = {0};
    CHECK(!Hid_KbdSame(r, z));
    Hid_KbdClear(r);
    CHECK(Hid_KbdSame(r, z));

    hid_cq_t c;
    uint16_t u = 1;
    Hid_CqInit(&c);
    CHECK(Hid_CqPeek(&c, &u) == 0);
    CHECK(Hid_CqTap(&c, 0xE9));
    CHECK(Hid_CqPeek(&c, &u) && u == 0xE9);
    Hid_CqPop(&c);
    CHECK(Hid_CqPeek(&c, &u) && u == 0);
    Hid_CqPop(&c);
    CHECK(Hid_CqPeek(&c, &u) == 0);
    int taps = 0;
    while (Hid_CqTap(&c, 0xEA))
        taps++;
    CHECK(taps == (HID_CQ_SIZE - 1) / 2 && c.dropped == 1);
}

static void TestLink(void)
{
    uint8_t frame[LINK_MAX_FRAME];
    uint8_t kbd[8] = {0x02, 0, 0x5F, 0x60, 0, 0, 0, 0};
    uint32_t n = Link_Encode(LINK_T_KBD, kbd, 8, frame);
    CHECK(n == 12 && frame[0] == LINK_SOF && frame[1] == LINK_T_KBD && frame[2] == 8);
    CHECK(Link_Encode(LINK_T_KBD, kbd, 17, frame) == 0);
    n = Link_Encode(LINK_T_KBD, kbd, 8, frame);

    link_rx_t rx;
    Link_RxInit(&rx);
    /* Garbage (including a fake start byte) before a real frame. */
    const uint8_t junk[] = {0x00, 0xA5, 0x33, 0xFF, 0x12, 0xA5};
    int got = 0;
    for (unsigned i = 0; i < sizeof junk; i++)
        got += Link_RxFeed(&rx, junk[i]);
    for (uint32_t i = 0; i < n; i++)
        got += Link_RxFeed(&rx, frame[i]);
    /* The junk may swallow the first frame; a second copy must always decode. */
    for (uint32_t i = 0; i < n; i++)
        got += Link_RxFeed(&rx, frame[i]);
    CHECK(got >= 1);
    CHECK(rx.type == LINK_T_KBD && rx.len == 8 && memcmp(rx.payload, kbd, 8) == 0);

    /* A corrupted byte is rejected, the next frame is fine. */
    Link_RxInit(&rx);
    frame[5] ^= 0x40;
    got = 0;
    for (uint32_t i = 0; i < n; i++)
        got += Link_RxFeed(&rx, frame[i]);
    CHECK(got == 0 && rx.frames_bad == 1);
    frame[5] ^= 0x40;
    for (uint32_t i = 0; i < n; i++)
        got += Link_RxFeed(&rx, frame[i]);
    CHECK(got == 1 && rx.frames_ok == 1);

    /* Zero-length frame. */
    n = Link_Encode(LINK_T_HELLO, NULL, 0, frame);
    Link_RxInit(&rx);
    got = 0;
    for (uint32_t i = 0; i < n; i++)
        got += Link_RxFeed(&rx, frame[i]);
    CHECK(got == 1 && rx.type == LINK_T_HELLO && rx.len == 0);

    /* Known CRC-8 (poly 0x07) check value for "123456789" is 0xF4. */
    CHECK(Link_Crc8((const uint8_t *)"123456789", 9) == 0xF4);

    /* A length byte over the maximum is rejected without reading on. */
    const uint8_t bad[] = {0xA5, 0x01, 0x40};
    Link_RxInit(&rx);
    for (unsigned i = 0; i < sizeof bad; i++)
        (void)Link_RxFeed(&rx, bad[i]);
    CHECK(rx.frames_bad == 1 && rx.state == 0);
}

int main(void)
{
    TestMechanical();
    TestMagneticUncalibrated();
    TestCalibration();
    TestCurve();
    TestDrift();
    TestRapidTrigger();
    TestSources();
    TestEncoder();
    TestHid();
    TestLink();
    if (failures)
    {
        printf("%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("PASS: v1 logic (key engine, encoder, reports, wireless link)\n");
    return 0;
}
