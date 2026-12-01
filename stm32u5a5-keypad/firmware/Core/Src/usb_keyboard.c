/* usb_keyboard.c - USB HID for v1: a boot keyboard plus consumer control.
 *
 * Interface 0: the same 8-byte boot keyboard as the verified 8K firmware
 *   (endpoint 0x81, 8 bytes, bInterval 1 at High Speed = every 125 us).
 * Interface 1 (new in v1): consumer control for the encoder, one 16-bit usage
 *   (0x00E9 Volume Up, 0x00EA Volume Down, 0x00E2 Mute, 0 = released) on
 *   endpoint 0x82, polled every 1 ms; volume steps do not need 8K.
 * Interfaces 2 and 3 (console): a CDC-ACM serial port ("USB Serial Device
 *   (COMx)" in Windows, built-in driver), joined by an Interface Association
 *   Descriptor. Notification endpoint 0x83, bulk OUT 0x04, bulk IN 0x84.
 *   tools/keypad-console.ps1 opens it; it shows every key event and accepts
 *   commands (see app.c). Text is only queued while a terminal has the port
 *   open, so a closed console costs nothing.
 * Separate interfaces instead of report IDs keeps interface 0 exactly the boot
 * keyboard a BIOS understands. No vendor driver is needed on any OS.
 *
 * bcdDevice is 2.01 (1.00 = old keyboard, 2.00 = v1 without the console):
 * Windows remembers devices by VID, PID and bcdDevice, so a new number makes
 * it read the new descriptors instead of reusing what it stored before.
 */
#include "board_config.h"
#include "keyboard.h"
#include "main.h"
#include "usbd_ctlreq.h"
#include "usbd_ioreq.h"
#include "v1_config.h"

USBD_HandleTypeDef usb_device;
volatile uint8_t keyboard_busy, consumer_busy;
volatile uint32_t keyboard_epoch;

extern PCD_HandleTypeDef hpcd; /* usb_port.c */

/* Console endpoints */
#define EP_CDC_NOTIFY 0x83U
#define EP_CDC_OUT 0x04U
#define EP_CDC_IN 0x84U
#define CDC_NOTIFY_SIZE 16U
#define CDC_TX_RING 4096U /* power of two */
#define CDC_RX_RING 128U  /* power of two */

/* Consumer endpoint interval: 1 ms at either speed. High Speed counts
 * 2^(bInterval-1) microframes, so 4 = 8 x 125 us.
 */
#define CONSUMER_HS_BINTERVAL 4U
#define CONSUMER_FS_BINTERVAL 1U

/* tx buffers must stay valid until the endpoint completes. control_report is
 * separate so a GET_REPORT cannot corrupt a transfer in flight. leds holds the
 * host's Num/Caps/Scroll Lock state from SET_REPORT on interface 0.
 */
static uint8_t protocol = 1, alt, leds, tx[8], cc_tx[2], control_report[8];
static volatile uint8_t leds_known; /* host has sent its lock-LED state at least once */
static volatile uint8_t idle; /* SET_IDLE on interface 0, units of 4 ms */
/* Which control OUT data stage is pending: 1 = keyboard LEDs, 2 = CDC line coding. */
static volatile uint8_t ctl_pending;

/* Console state. TX ring: written and drained by the foreground only. RX ring:
 * filled in the USB interrupt, emptied by the foreground.
 */
static uint8_t cdc_tx_ring[CDC_TX_RING], cdc_tx_packet[512];
static uint32_t cdc_tx_head, cdc_tx_tail, cdc_tx_dropped;
static volatile uint8_t cdc_tx_busy, cdc_dtr;
static volatile uint32_t cdc_open_count;
static uint8_t cdc_rx_packet[512], cdc_rx_ring[CDC_RX_RING];
static volatile uint32_t cdc_rx_head, cdc_rx_tail;
/* Line coding is stored and echoed back only: a USB COM port has no baud rate. */
static uint8_t cdc_line[7] = {0x00, 0xC2, 0x01, 0x00, 0, 0, 8}, cdc_line_rx[7];
static uint32_t last_report_ms;

/* Boot keyboard report descriptor (unchanged from the verified firmware). */
static uint8_t report_descriptor[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x05, 0x75, 0x01,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06,
    0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xc0};

/* Consumer control: Usage Page 0x0C, Consumer Control collection, one 16-bit
 * array field holding a usage from 0 to 0x3FF.
 */
static uint8_t consumer_descriptor[] = {0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x15, 0x00,
                                        0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03,
                                        0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xC0};

/* Configuration: 125 bytes, four interfaces, bus powered, 100 mA.
 * Offsets used below: 18 = keyboard HID descriptor, 33 = keyboard bInterval,
 * 43 = consumer HID descriptor, 58 = consumer bInterval, 101 = console
 * notification bInterval, 115/116 and 122/123 = console bulk packet size.
 */
#define CFG_LEN 125U
#define CFG_KBD_HID 18U
#define CFG_KBD_INTERVAL 33U
#define CFG_CC_HID 43U
#define CFG_CC_INTERVAL 58U
#define CFG_CDC_NOTIFY_INTERVAL 101U
#define CFG_CDC_OUT_SIZE 115U
#define CFG_CDC_IN_SIZE 122U
static uint8_t cfg[CFG_LEN] = {
    /* configuration */ 9, 2, CFG_LEN, 0, 4, 1, 0, 0x80, 50,
    /* interface 0: HID, boot subclass, keyboard protocol */ 9, 4, 0, 0, 1, 3, 1, 1, 0,
    /* HID 1.11, 1 report descriptor */ 9, 0x21, 0x11, 0x01, 0, 1, 0x22, sizeof(report_descriptor), 0,
    /* endpoint 0x81 interrupt IN, 8 bytes */ 7, 5, 0x81, 3, 8, 0, 1,
    /* interface 1: HID, no subclass */ 9, 4, 1, 0, 1, 3, 0, 0, 0,
    /* HID 1.11 */ 9, 0x21, 0x11, 0x01, 0, 1, 0x22, sizeof(consumer_descriptor), 0,
    /* endpoint 0x82 interrupt IN, 2 bytes */ 7, 5, 0x82, 3, 2, 0, 1,
    /* IAD: interfaces 2-3 = CDC ACM */ 8, 0x0B, 2, 2, 0x02, 0x02, 0x01, 0,
    /* interface 2: CDC control */ 9, 4, 2, 0, 1, 0x02, 0x02, 0x01, 0,
    /* header, CDC 1.10 */ 5, 0x24, 0x00, 0x10, 0x01,
    /* call management, data interface 3 */ 5, 0x24, 0x01, 0x00, 3,
    /* ACM: line coding + control line state */ 4, 0x24, 0x02, 0x02,
    /* union: 2 controls 3 */ 5, 0x24, 0x06, 2, 3,
    /* endpoint 0x83 interrupt IN (never used) */ 7, 5, EP_CDC_NOTIFY, 3, CDC_NOTIFY_SIZE, 0, 8,
    /* interface 3: CDC data */ 9, 4, 3, 0, 2, 0x0A, 0, 0, 0,
    /* endpoint 0x04 bulk OUT */ 7, 5, EP_CDC_OUT, 2, 0x00, 0x02, 0,
    /* endpoint 0x84 bulk IN */ 7, 5, EP_CDC_IN, 2, 0x00, 0x02, 0};
static uint8_t other[CFG_LEN];
static uint8_t qualifier[] = {10, 6, 0, 2, 0xEF, 0x02, 0x01, 64, 1, 0};

static void SetIntervals(uint8_t *c, uint8_t high_speed)
{
    c[CFG_KBD_INTERVAL] = high_speed ? USB_HS_BINTERVAL : USB_FS_BINTERVAL;
    c[CFG_CC_INTERVAL] = high_speed ? CONSUMER_HS_BINTERVAL : CONSUMER_FS_BINTERVAL;
    /* Console: notification every 16 ms; bulk 512 bytes at HS, 64 at FS. */
    c[CFG_CDC_NOTIFY_INTERVAL] = high_speed ? 8U : 16U;
    c[CFG_CDC_OUT_SIZE] = c[CFG_CDC_IN_SIZE] = high_speed ? 0x00U : 64U;
    c[CFG_CDC_OUT_SIZE + 1U] = c[CFG_CDC_IN_SIZE + 1U] = high_speed ? 0x02U : 0x00U;
}

static uint16_t CdcBulkSize(const USBD_HandleTypeDef *d)
{
    return d->dev_speed == USBD_SPEED_HIGH ? 512U : 64U;
}
static uint8_t *GetFullSpeedConfig(uint16_t *n)
{
    cfg[1] = 2;
    SetIntervals(cfg, 0);
    *n = sizeof cfg;
    return cfg;
}
static uint8_t *GetHighSpeedConfig(uint16_t *n)
{
    cfg[1] = 2;
    SetIntervals(cfg, 1);
    *n = sizeof cfg;
    return cfg;
}
static uint8_t *GetOtherSpeedConfig(uint16_t *n)
{
    memcpy(other, cfg, sizeof cfg);
    other[1] = 7;
    SetIntervals(other, usb_device.dev_speed != USBD_SPEED_HIGH);
    *n = sizeof other;
    return other;
}
static uint8_t *GetQualifier(uint16_t *n)
{
    *n = sizeof qualifier;
    return qualifier;
}

/* The host selected the configuration. epoch tells the application that the
 * connection is new, so stale key state is not replayed.
 */
static uint8_t Keyboard_Init(USBD_HandleTypeDef *d, uint8_t c)
{
    (void)c;
    uint8_t hs = d->dev_speed == USBD_SPEED_HIGH;
    keyboard_busy = consumer_busy = 0;
    keyboard_epoch++;
    idle = 0;
    protocol = 1;
    leds = 0;
    leds_known = 0;
    memset(tx, 0, sizeof tx);
    memset(cc_tx, 0, sizeof cc_tx);
    d->ep_in[1].is_used = 1;
    d->ep_in[1].bInterval = hs ? USB_HS_BINTERVAL : USB_FS_BINTERVAL;
    d->ep_in[2].is_used = 1;
    d->ep_in[2].bInterval = hs ? CONSUMER_HS_BINTERVAL : CONSUMER_FS_BINTERVAL;
    uint16_t mps = CdcBulkSize(d);
    cdc_tx_busy = 0;
    cdc_dtr = 0;
    d->ep_in[EP_CDC_NOTIFY & 0x0FU].is_used = 1;
    d->ep_in[EP_CDC_NOTIFY & 0x0FU].maxpacket = CDC_NOTIFY_SIZE;
    d->ep_in[EP_CDC_NOTIFY & 0x0FU].bInterval = hs ? 8U : 16U;
    d->ep_in[EP_CDC_IN & 0x0FU].is_used = 1;
    d->ep_in[EP_CDC_IN & 0x0FU].maxpacket = mps;
    d->ep_out[EP_CDC_OUT & 0x0FU].is_used = 1;
    d->ep_out[EP_CDC_OUT & 0x0FU].maxpacket = mps;
    if (USBD_LL_OpenEP(d, 0x81, USBD_EP_TYPE_INTR, 8) != USBD_OK ||
        USBD_LL_OpenEP(d, 0x82, USBD_EP_TYPE_INTR, 2) != USBD_OK ||
        USBD_LL_OpenEP(d, EP_CDC_NOTIFY, USBD_EP_TYPE_INTR, CDC_NOTIFY_SIZE) != USBD_OK ||
        USBD_LL_OpenEP(d, EP_CDC_IN, USBD_EP_TYPE_BULK, mps) != USBD_OK ||
        USBD_LL_OpenEP(d, EP_CDC_OUT, USBD_EP_TYPE_BULK, mps) != USBD_OK)
        return USBD_FAIL;
    return USBD_LL_PrepareReceive(d, EP_CDC_OUT, cdc_rx_packet, mps);
}
static uint8_t Keyboard_DeInit(USBD_HandleTypeDef *d, uint8_t c)
{
    (void)c;
    keyboard_busy = consumer_busy = 0;
    keyboard_epoch++;
    d->ep_in[1].is_used = 0;
    d->ep_in[2].is_used = 0;
    d->ep_in[EP_CDC_NOTIFY & 0x0FU].is_used = 0;
    d->ep_in[EP_CDC_IN & 0x0FU].is_used = 0;
    d->ep_out[EP_CDC_OUT & 0x0FU].is_used = 0;
    cdc_tx_busy = 0;
    cdc_dtr = 0;
    (void)USBD_LL_CloseEP(d, 0x81);
    (void)USBD_LL_CloseEP(d, EP_CDC_NOTIFY);
    (void)USBD_LL_CloseEP(d, EP_CDC_IN);
    (void)USBD_LL_CloseEP(d, EP_CDC_OUT);
    return USBD_LL_CloseEP(d, 0x82);
}

/* CDC-ACM class requests used by Windows usbser and terminal programs:
 * 0x20 SET_LINE_CODING, 0x21 GET_LINE_CODING, 0x22 SET_CONTROL_LINE_STATE
 * (bit 0 = DTR = a terminal opened the port), 0x23 SEND_BREAK.
 */
static uint8_t CdcClassRequest(USBD_HandleTypeDef *d, USBD_SetupReqTypedef *r)
{
    switch (r->bRequest)
    {
    case 0x20:
        if (r->wLength != sizeof cdc_line_rx)
            break;
        ctl_pending = 2;
        return USBD_CtlPrepareRx(d, cdc_line_rx, sizeof cdc_line_rx);
    case 0x21:
        return USBD_CtlSendData(d, cdc_line, MIN(sizeof cdc_line, r->wLength));
    case 0x22:
    {
        uint8_t now = (uint8_t)(r->wValue & 1U);
        if (now && !cdc_dtr)
            cdc_open_count++;
        cdc_dtr = now;
        return USBD_OK;
    }
    case 0x23:
        return USBD_OK;
    default:
        break;
    }
    USBD_CtlError(d, r);
    return USBD_FAIL;
}

/* Control requests. Interface 0 supports everything a boot keyboard needs
 * (protocol, idle, GET_REPORT, SET_REPORT for the lock LEDs). Interface 1
 * supports GET_REPORT, idle (accepted, not used) and its descriptors.
 * Unknown or wrong-size requests are stalled instead of overrunning buffers.
 */
static uint8_t Keyboard_Setup(USBD_HandleTypeDef *d, USBD_SetupReqTypedef *r)
{
    uint8_t *p = 0;
    uint16_t n = 0;
    uint8_t itf = LOBYTE(r->wIndex);
    if (itf > 3U)
        goto bad;
    if (itf >= 2U && (r->bmRequest & USB_REQ_TYPE_MASK) == USB_REQ_TYPE_CLASS)
        return CdcClassRequest(d, r);
    if (itf >= 2U && (r->bmRequest & USB_REQ_TYPE_MASK) == USB_REQ_TYPE_STANDARD &&
        r->bRequest == USB_REQ_GET_DESCRIPTOR)
        goto bad; /* CDC interfaces have no HID descriptors */
    if ((r->bmRequest & USB_REQ_TYPE_MASK) == USB_REQ_TYPE_CLASS)
    {
        switch (r->bRequest)
        {
        case 0x0b: /* SET_PROTOCOL */
            if (itf != 0U)
                goto bad;
            protocol = r->wValue & 1;
            return USBD_OK;
        case 0x03: /* GET_PROTOCOL */
            if (itf != 0U)
                goto bad;
            p = &protocol;
            n = 1;
            break;
        case 0x0a: /* SET_IDLE */
            if (itf == 0U)
                idle = r->wValue >> 8;
            return USBD_OK;
        case 0x02: /* GET_IDLE */
            control_report[0] = itf == 0U ? idle : 0;
            p = control_report;
            n = 1;
            break;
        case 0x01: /* GET_REPORT */
            if (itf == 0U)
            {
                memcpy(control_report, tx, 8);
                n = 8;
            }
            else
            {
                memcpy(control_report, cc_tx, 2);
                n = 2;
            }
            p = control_report;
            break;
        case 0x09: /* SET_REPORT: keyboard LEDs */
            if (itf == 0U && r->wLength == 1 && (r->wValue >> 8) == 2)
            {
                ctl_pending = 1;
                return USBD_CtlPrepareRx(d, &leds, 1);
            }
            goto bad;
        default:
            goto bad;
        }
    }
    else if ((r->bmRequest & USB_REQ_TYPE_MASK) == USB_REQ_TYPE_STANDARD)
    {
        switch (r->bRequest)
        {
        case USB_REQ_GET_DESCRIPTOR:
            if ((r->wValue >> 8) == 0x22)
            {
                p = itf == 0U ? report_descriptor : consumer_descriptor;
                n = itf == 0U ? sizeof report_descriptor : sizeof consumer_descriptor;
            }
            else if ((r->wValue >> 8) == 0x21)
            {
                p = cfg + (itf == 0U ? CFG_KBD_HID : CFG_CC_HID);
                n = 9;
            }
            else
            {
                goto bad;
            }
            break;
        case USB_REQ_GET_INTERFACE:
            p = &alt;
            n = 1;
            break;
        case USB_REQ_SET_INTERFACE:
            if (r->wValue != 0)
                goto bad;
            return USBD_OK;
        case USB_REQ_GET_STATUS:
            control_report[0] = control_report[1] = 0;
            p = control_report;
            n = 2;
            break;
        default:
            goto bad;
        }
    }
    else
        goto bad;
    return USBD_CtlSendData(d, p, MIN(n, r->wLength));
bad:
    USBD_CtlError(d, r);
    return USBD_FAIL;
}

/* Interrupt or bulk IN complete: that endpoint's buffer may be reused. */
static uint8_t Keyboard_DataIn(USBD_HandleTypeDef *d, uint8_t epnum)
{
    (void)d;
    switch (epnum & 0x7FU)
    {
    case 2U:
        consumer_busy = 0;
        break;
    case (EP_CDC_IN & 0x0FU):
        cdc_tx_busy = 0;
        break;
    case 1U:
        keyboard_busy = 0;
        break;
    default:
        break;
    }
    return USBD_OK;
}

/* Console bytes typed in the terminal. */
static uint8_t Keyboard_DataOut(USBD_HandleTypeDef *d, uint8_t epnum)
{
    if (epnum != (EP_CDC_OUT & 0x0FU))
        return USBD_OK;
    uint32_t n = USBD_LL_GetRxDataSize(d, epnum);
    for (uint32_t i = 0; i < n && i < sizeof cdc_rx_packet; i++)
    {
        if (cdc_rx_head - cdc_rx_tail < CDC_RX_RING)
        {
            cdc_rx_ring[cdc_rx_head & (CDC_RX_RING - 1U)] = cdc_rx_packet[i];
            cdc_rx_head++;
        }
    }
    return USBD_LL_PrepareReceive(d, EP_CDC_OUT, cdc_rx_packet, CdcBulkSize(d));
}

/* The data stage of a control OUT finished: keyboard LEDs or CDC line coding. */
static uint8_t Keyboard_ControlRxReady(USBD_HandleTypeDef *d)
{
    (void)d;
    if (ctl_pending == 2U)
        memcpy(cdc_line, cdc_line_rx, sizeof cdc_line);
    else if (ctl_pending == 1U)
        leds_known = 1;
    ctl_pending = 0;
    return USBD_OK;
}
USBD_ClassTypeDef keyboard_class = {.Init = Keyboard_Init,
                                    .DeInit = Keyboard_DeInit,
                                    .Setup = Keyboard_Setup,
                                    .EP0_RxReady = Keyboard_ControlRxReady,
                                    .DataIn = Keyboard_DataIn,
                                    .DataOut = Keyboard_DataOut,
                                    .GetHSConfigDescriptor = GetHighSpeedConfig,
                                    .GetFSConfigDescriptor = GetFullSpeedConfig,
                                    .GetOtherSpeedConfigDescriptor = GetOtherSpeedConfig,
                                    .GetDeviceQualifierDescriptor = GetQualifier};

uint8_t Keyboard_IsConfigured(void)
{
    return usb_device.dev_state == USBD_STATE_CONFIGURED;
}

uint8_t Keyboard_HostLeds(void)
{
    return leds;
}

uint8_t Keyboard_HostLedsKnown(void)
{
    return leds_known;
}

/* The caller masks interrupts briefly around these (see app.c). Each returns 1
 * only after the USB layer accepted the report; busy returns 0. The payload is
 * copied into the persistent buffer, never sent from the caller's memory.
 */
uint8_t Keyboard_SendReport(const uint8_t report[8])
{
    if (usb_device.dev_state != USBD_STATE_CONFIGURED || keyboard_busy)
        return 0;
    uint8_t old[8];
    memcpy(old, tx, 8);
    memcpy(tx, report, 8);
    keyboard_busy = 1;
    if (USBD_LL_Transmit(&usb_device, 0x81, tx, 8) != USBD_OK)
    {
        keyboard_busy = 0;
        memcpy(tx, old, 8);
        return 0;
    }
    last_report_ms = HAL_GetTick();
    return 1;
}

uint8_t Consumer_SendReport(uint16_t usage)
{
    if (usb_device.dev_state != USBD_STATE_CONFIGURED || consumer_busy)
        return 0;
    uint8_t old0 = cc_tx[0], old1 = cc_tx[1];
    cc_tx[0] = (uint8_t)(usage & 0xFFU);
    cc_tx[1] = (uint8_t)(usage >> 8);
    consumer_busy = 1;
    if (USBD_LL_Transmit(&usb_device, 0x82, cc_tx, 2) != USBD_OK)
    {
        consumer_busy = 0;
        cc_tx[0] = old0;
        cc_tx[1] = old1;
        return 0;
    }
    return 1;
}

/* ---- Console API (foreground) ---- */
uint32_t Cdc_Write(const char *data, uint32_t len)
{
    if (!cdc_dtr || usb_device.dev_state != USBD_STATE_CONFIGURED)
        return 0; /* nobody is listening: drop instead of filling the ring */
    uint32_t space = CDC_TX_RING - (cdc_tx_head - cdc_tx_tail);
    uint32_t n = len < space ? len : space;
    for (uint32_t i = 0; i < n; i++)
        cdc_tx_ring[(cdc_tx_head + i) & (CDC_TX_RING - 1U)] = (uint8_t)data[i];
    cdc_tx_head += n;
    cdc_tx_dropped += len - n;
    return n;
}

/* Moves queued text to the bulk IN endpoint. Caller masks interrupts. At most
 * 511 bytes and never an exact multiple of the packet size, so every transfer
 * ends in a short packet and the PC shows the text at once.
 */
void Cdc_Task(void)
{
    if (usb_device.dev_state != USBD_STATE_CONFIGURED || cdc_tx_busy)
        return;
    if (!cdc_dtr)
    {
        cdc_tx_tail = cdc_tx_head; /* terminal closed: forget unsent text */
        return;
    }
    uint32_t avail = cdc_tx_head - cdc_tx_tail;
    if (avail == 0U)
        return;
    uint32_t mps = CdcBulkSize(&usb_device);
    uint32_t n = avail < 511U ? avail : 511U;
    if (n >= mps && (n % mps) == 0U)
        n--;
    for (uint32_t i = 0; i < n; i++)
        cdc_tx_packet[i] = cdc_tx_ring[(cdc_tx_tail + i) & (CDC_TX_RING - 1U)];
    cdc_tx_busy = 1;
    if (USBD_LL_Transmit(&usb_device, EP_CDC_IN, cdc_tx_packet, n) == USBD_OK)
        cdc_tx_tail += n;
    else
        cdc_tx_busy = 0;
}

int32_t Cdc_GetChar(void)
{
    if (cdc_rx_tail == cdc_rx_head)
        return -1;
    int32_t c = cdc_rx_ring[cdc_rx_tail & (CDC_RX_RING - 1U)];
    cdc_rx_tail++;
    return c;
}

uint8_t Cdc_TerminalOpen(void)
{
    return cdc_dtr && usb_device.dev_state == USBD_STATE_CONFIGURED;
}

uint32_t Cdc_OpenCount(void)
{
    return cdc_open_count;
}

uint32_t Cdc_Dropped(void)
{
    return cdc_tx_dropped;
}

/* HID SET_IDLE may ask for periodic repeats of the whole keyboard report. */
void Keyboard_Idle(void)
{
    if (idle && !keyboard_busy && (uint32_t)(HAL_GetTick() - last_report_ms) >= (uint32_t)idle * 4)
    {
        uint8_t again[8];
        memcpy(again, tx, 8);
        (void)Keyboard_SendReport(again);
    }
}

/* ST demonstration VID 0483 / PID 5710: prototype only. bcdDevice 2.01.
 * Class EF/02/01 = "uses Interface Association Descriptors" (the console). */
static uint8_t device[] = {18, 1, 0, 2, 0xEF, 0x02, 0x01, 64, 0x83, 0x04, 0x10, 0x57, 0x01, 0x02, 1, 2, 3, 1};
static uint8_t lang[] = {4, 3, 9, 4}, str[128];
static uint8_t *GetDeviceDescriptor(USBD_SpeedTypeDef s, uint16_t *n)
{
    (void)s;
    *n = sizeof device;
    return device;
}
static uint8_t *GetLanguageDescriptor(USBD_SpeedTypeDef s, uint16_t *n)
{
    (void)s;
    *n = sizeof lang;
    return lang;
}
static uint8_t *MakeStringDescriptor(const char *t, uint16_t *n)
{
    USBD_GetString((uint8_t *)t, str, n);
    return str;
}
static uint8_t *GetManufacturer(USBD_SpeedTypeDef s, uint16_t *n)
{
    (void)s;
    return MakeStringDescriptor("Capstone", n);
}
static uint8_t *GetProduct(USBD_SpeedTypeDef s, uint16_t *n)
{
    (void)s;
    return MakeStringDescriptor(V1_USB_PRODUCT, n);
}
/* The unique MCU ID gives each board a stable USB serial number. */
static uint8_t *GetSerial(USBD_SpeedTypeDef s, uint16_t *n)
{
    (void)s;
    static char hex[25];
    uint32_t uid[3] = {HAL_GetUIDw0(), HAL_GetUIDw1(), HAL_GetUIDw2()};
    for (unsigned i = 0; i < 24; i++)
        hex[i] = "0123456789ABCDEF"[(uid[i / 8] >> (28 - 4 * (i % 8))) & 15];
    return MakeStringDescriptor(hex, n);
}
static uint8_t *GetInterfaceLabel(USBD_SpeedTypeDef s, uint16_t *n)
{
    (void)s;
    return MakeStringDescriptor("Keypad", n);
}
USBD_DescriptorsTypeDef keyboard_descriptors = {
    GetDeviceDescriptor, GetLanguageDescriptor, GetManufacturer,  GetProduct,
    GetSerial,           GetInterfaceLabel,     GetInterfaceLabel};
