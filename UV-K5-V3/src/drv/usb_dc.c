/* SPDX-License-Identifier: Apache-2.0
 *
 * The driver of the USB controller, unchanged from vendor, with one thing added to its interrupt.
 *
 * The end of the data and the end of the status stage of a request each raise an interrupt. When the
 * interrupt of the transmitter holds up this one, both arrive as one: the driver then takes the next request
 * for the end of the status stage and leaves it lying there. The computer gets no answer and, plugged in
 * during a transmission, does not find the radio before it tries again.
 */
#include "usb_config.h"

#undef USBD_IRQHandler
#define USBD_IRQHandler vendor_irq
#include "../../vendor/cherryusb/port/usb_dc_py32.c"
#undef USBD_IRQHandler

void USB_IRQHandler(void);
void USB_IRQHandler(void)
{
    vendor_irq();

    uint8_t old = pyusb_get_active_ep();
    pyusb_set_active_ep(0);
    /* A request is there, the driver is ready for one, and no interrupt is on its way that would tell: the
     * order matters, the interrupt comes with the request. */
    if (usb_ep0_state == USB_EP0_STATE_SETUP && (USB->EP0_CSR & USB_CSR0_OUTPKTRDY) &&
        !NVIC_GetPendingIRQ(USB_IRQn))
        handle_ep0();
    pyusb_set_active_ep(old);
}
