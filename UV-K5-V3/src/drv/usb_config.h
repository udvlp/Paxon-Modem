/*
 * Copyright (c) 2022, sakumisu
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Configuration of CherryUSB for this firmware.
 */
#ifndef CHERRYUSB_CONFIG_H
#define CHERRYUSB_CONFIG_H

#include "py32f0xx.h"

#define CONFIG_USB_PRINTF(...)
#define usb_malloc(size) malloc(size)
#define usb_free(ptr)    free(ptr)
#define CONFIG_USB_DBG_LEVEL USB_DBG_ERROR

#define CONFIG_USB_ALIGN_SIZE 4
#define USB_NOCACHE_RAM_SECTION __attribute__((section(".noncacheable")))

/* The longest answer on endpoint 0: a string descriptor. */
#define CONFIG_USBDEV_REQUEST_BUFFER_LEN 128

#define USBD_IRQn       USB_IRQn
#define USBD_IRQHandler USB_IRQHandler

#endif
