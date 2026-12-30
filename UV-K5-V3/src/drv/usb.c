/* SPDX-License-Identifier: Apache-2.0
 *
 * The serial port on USB-C, see usb.h. Descriptors and start-up after App/usb/usbd_cdc_if.c
 * and App/driver/vcp.c of https://github.com/armel/uv-k1-k5v3-firmware-custom, Copyright 2025
 * muzkr and contributors; changed.
 */
#include "usb.h"

#include <string.h>

#include "hw.h"
#include "py32f071_ll_bus.h"
#include "py32f071_ll_gpio.h"
#include "usbd_cdc.h"
#include "usbd_core.h"

#define EP_IN  0x81
#define EP_OUT 0x02
#define EP_INT 0x83

/* As armel's firmware: UV Studio and drivers know the device by them. */
#define VID 0x36B7
#define PID 0xFFFF

#define CONFIG_SIZE (9 + CDC_ACM_DESCRIPTOR_LEN)
#define C(c) (c), 0x00

static const uint8_t descriptor[] = {
    USB_DEVICE_DESCRIPTOR_INIT(USB_2_0, 0xEF, 0x02, 0x01, VID, PID, 0x0100, 0x01),
    USB_CONFIG_DESCRIPTOR_INIT(CONFIG_SIZE, 0x02, 0x01, USB_CONFIG_BUS_POWERED, 100),
    CDC_ACM_DESCRIPTOR_INIT(0x00, EP_INT, EP_OUT, EP_IN, 0x02),
    USB_LANGID_INIT(1033),
    /* manufacturer */
    2 + 2 * 9, USB_DESCRIPTOR_TYPE_STRING,
    C('Q'), C('u'), C('a'), C('n'), C('s'), C('h'), C('e'), C('n'), C('g'),
    /* product */
    2 + 2 * 14, USB_DESCRIPTOR_TYPE_STRING,
    C('U'), C('V'), C('-'), C('K'), C('5'), C('-'), C('V'), C('3'), C(' '), C('6'), C('P'),
    C('A'), C('C'), C('K'),
    /* serial number */
    2 + 2 * 6, USB_DESCRIPTOR_TYPE_STRING,
    C('6'), C('P'), C('0'), C('0'), C('0'), C('1'),
    0x00,
};

#define RX_SIZE 512u  /* power of two */
#define TX_SIZE 1536u /* two of the longest frames */
#define TX_PACKET 63u /* never a full packet: none needs a zero-length one behind it */
#define OPEN_MS 5000u

USB_MEM_ALIGNX static uint8_t out_packet[64];
USB_MEM_ALIGNX static uint8_t in_packet[64];

static uint8_t rx[RX_SIZE];
static volatile uint32_t rx_w, rx_r;
static volatile bool rx_held; /* the endpoint waits for room */

static uint8_t tx[TX_SIZE];
static uint32_t tx_w, tx_n; /* main loop only */
static volatile bool tx_busy;

static volatile bool configured, dtr, heard, restarted;
static volatile bool suspended; /* the bus is silent: unplugged, or the computer sleeps */
static uint32_t heard_at, now;
static bool open;

static inline uint32_t usb_lock(void)
{
    uint32_t on = NVIC_GetEnableIRQ(USB_IRQn);
    NVIC_DisableIRQ(USB_IRQn);
    return on;
}
static inline void usb_unlock(uint32_t on)
{
    if (on)
        NVIC_EnableIRQ(USB_IRQn);
}

/* ------------------------------------------- called from the USB interrupt ---- */

void usbd_configure_done_callback(void)
{
    /* Plugged in again, perhaps: nobody has the port open yet, and what the host sent before may
     * still fill the ring. */
    tx_busy = false;
    dtr = heard = false;
    restarted = true;
    configured = true;
    suspended = false;
    rx_held = RX_SIZE - (rx_w - rx_r) < sizeof out_packet;
    if (!rx_held)
        usbd_ep_start_read(EP_OUT, out_packet, sizeof out_packet);
}

static void bulk_out(uint8_t ep, uint32_t n)
{
    (void)ep;
    uint32_t w = rx_w;
    for (uint32_t i = 0; i < n; i++)
        rx[w++ & (RX_SIZE - 1u)] = out_packet[i];
    rx_w = w;
    suspended = false;
    if (n)
        heard = true;
    if (RX_SIZE - (w - rx_r) >= sizeof out_packet)
        usbd_ep_start_read(EP_OUT, out_packet, sizeof out_packet);
    else
        rx_held = true;
}

static void bulk_in(uint8_t ep, uint32_t n)
{
    (void)ep;
    (void)n;
    tx_busy = false;
}

void usbd_cdc_acm_set_dtr(uint8_t intf, bool on)
{
    (void)intf;
    dtr = on;
    suspended = false;
}

/* The battery keeps the device alive without the cable, so it sees no reset, only silence. DTR stays:
 * after a computer has slept the port may still be open. */
static void bus_event(uint8_t event, void *arg)
{
    (void)arg;
    if (event == USBD_EVENT_SUSPEND)
        suspended = true;
    else if (event == USBD_EVENT_RESUME || event == USBD_EVENT_RESET)
        suspended = false;
}

/* --------------------------------------------------------------- main loop ---- */

static struct usbd_endpoint ep_out = {.ep_addr = EP_OUT, .ep_cb = bulk_out};
static struct usbd_endpoint ep_in = {.ep_addr = EP_IN, .ep_cb = bulk_in};
static struct usbd_interface intf0, intf1;

void usb_init(void)
{
    /* The boot loader may hand over with its own device attached: leave the bus first, or the
     * host keeps that one. D+ low for a while is an unplugged cable. */
    LL_APB1_GRP1_ForceReset(LL_APB1_GRP1_PERIPH_USBD);
    LL_GPIO_ResetOutputPin(GPIOA, LL_GPIO_PIN_12);
    LL_GPIO_SetPinMode(GPIOA, LL_GPIO_PIN_12, LL_GPIO_MODE_OUTPUT);
    delay_ms(50);
    LL_GPIO_SetPinMode(GPIOA, LL_GPIO_PIN_12, LL_GPIO_MODE_ANALOG);
    LL_APB1_GRP1_ReleaseReset(LL_APB1_GRP1_PERIPH_USBD);
    LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_USBD);

    usbd_desc_register(descriptor);
    usbd_cdc_acm_init_intf(&intf0);
    intf0.notify_handler = bus_event;
    usbd_add_interface(&intf0);
    usbd_add_interface(usbd_cdc_acm_init_intf(&intf1));
    usbd_add_endpoint(&ep_out);
    usbd_add_endpoint(&ep_in);
    usbd_initialize();
    NVIC_SetPriority(USB_IRQn, 2);
    NVIC_EnableIRQ(USB_IRQn);
}

bool usb_peek(uint8_t *b)
{
    if (rx_r == rx_w)
        return false;
    *b = rx[rx_r & (RX_SIZE - 1u)];
    return true;
}

void usb_pop(void)
{
    rx_r = rx_r + 1u;
    if (rx_held && RX_SIZE - (rx_w - rx_r) >= sizeof out_packet) {
        uint32_t s = usb_lock();
        rx_held = false;
        usbd_ep_start_read(EP_OUT, out_packet, sizeof out_packet);
        usb_unlock(s);
    }
}

bool usb_write(const uint8_t *data, unsigned len)
{
    if (!open)
        return true;
    if (TX_SIZE - tx_n < len)
        return false;
    for (unsigned i = 0; i < len; i++) {
        tx[tx_w] = data[i];
        if (++tx_w == TX_SIZE)
            tx_w = 0;
    }
    tx_n += len;
    return true;
}

bool usb_open(void)
{
    return open;
}

bool usb_connected(void)
{
    return configured && !suspended && usb_device_is_configured();
}

uint8_t usb_frame(void)
{
    return (uint8_t)*(volatile uint16_t *)(USBD_BASE + 0x0Cu);
}

void usb_poll(uint32_t ms)
{
    now = ms;
    if (restarted) {
        restarted = false;
        open = false;
        tx_n = 0;
    }
    if (heard) {
        heard = false;
        heard_at = ms;
        if (!open) {
            open = true;
            tx_n = 0;
        }
    }
    /* Somebody has the port open when DTR is set or bytes arrive; not every program sets DTR. */
    bool is_open = usb_connected() && (dtr || (open && now - heard_at < OPEN_MS));
    if (is_open != open) {
        open = is_open;
        tx_n = 0;
    }
    if (!open || tx_busy || tx_n == 0)
        return;
    unsigned n = tx_n < TX_PACKET ? tx_n : TX_PACKET;
    uint32_t r = tx_w >= tx_n ? tx_w - tx_n : tx_w + TX_SIZE - tx_n;
    for (unsigned i = 0; i < n; i++) {
        in_packet[i] = tx[r];
        if (++r == TX_SIZE)
            r = 0;
    }
    uint32_t s = usb_lock();
    tx_busy = true;
    if (usbd_ep_start_write(EP_IN, in_packet, n) == 0)
        tx_n -= n;
    else
        tx_busy = false;
    usb_unlock(s);
}
