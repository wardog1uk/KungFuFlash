/* This file is the part of the Lightweight USB device Stack for STM32 microcontrollers
 *
 * Copyright ©2016 Dmitry Filimonchuk <dmitrystu[at]gmail[dot]com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *   http://www.apache.org/licenses/LICENSE-2.0
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <stdint.h>
#include <stdbool.h>
#include "usb.h"

#define _MIN(a, b) ((a) < (b)) ? (a) : (b)

static void usbd_process_reset(usbd_device *dev) {
    dev->status.control_state = usbd_ctl_idle;
    dev->status.device_cfg = 0;
    ep_config(0, USB_EPTYPE_CONTROL, USBD_EP0_SIZE);
    setaddr(0);
}

static usbd_respond usbd_process_devrq (usbd_device *dev, usbd_ctlreq *req) {
    switch (req->bRequest) {
    case USB_STD_GET_CONFIG:
        req->data[0] = dev->status.device_cfg;
        return usbd_ack;
    case USB_STD_GET_DESCRIPTOR:
        if (req->wValue == ((USB_DTYPE_STRING << 8) | INTSERIALNO_DESCRIPTOR)) {
            dev->status.data_count = get_serialno_desc(req->data);
            return usbd_ack;
        }
        return cdc_getdesc(req, &(dev->status.data_ptr), &(dev->status.data_count));
    case USB_STD_GET_STATUS:
        req->data[0] = 0;
        req->data[1] = 0;
        return usbd_ack;
    case USB_STD_SET_ADDRESS:
        setaddr(req->wValue);
        return usbd_ack;
    case USB_STD_SET_CONFIG:
        if (cdc_setconf(dev, req->wValue) == usbd_ack) {
            dev->status.device_cfg = req->wValue;
            return usbd_ack;
        }
        break;
    default:
        break;
    }
    return usbd_fail;
}

static usbd_respond usbd_process_eptrq(usbd_ctlreq *req) {
    switch (req->bRequest) {
    case USB_STD_SET_FEATURE:
    case USB_STD_CLEAR_FEATURE:
        ep_setstall(req->wIndex, req->bRequest == USB_STD_SET_FEATURE);
        return usbd_ack;
    case USB_STD_GET_STATUS:
        req->data[0] = ep_isstalled(req->wIndex) ? 1 : 0;
        req->data[1] = 0;
        return usbd_ack;
    default:
        break;
    }
    return usbd_fail;
}

static usbd_respond usbd_process_request(usbd_device *dev, usbd_ctlreq *req) {
    usbd_respond r = cdc_control(dev, req);
    if (r != usbd_fail) return r;

    switch (req->bmRequestType & (USB_REQ_TYPE | USB_REQ_RECIPIENT)) {
    case USB_REQ_STANDARD | USB_REQ_DEVICE:
        return usbd_process_devrq(dev, req);
    case USB_REQ_STANDARD | USB_REQ_INTERFACE:
        if (req->bRequest == USB_STD_GET_STATUS) {
            req->data[0] = 0;
            req->data[1] = 0;
            return usbd_ack;
        }
        break;
    case USB_REQ_STANDARD | USB_REQ_ENDPOINT:
        return usbd_process_eptrq(req);
    default:
        break;
    }
    return usbd_fail;
}

static void usbd_stall_pid(usbd_device *dev, uint8_t ep) {
    ep_setstall(ep & 0x7F, 1);
    ep_setstall(ep | 0x80, 1);
    dev->status.control_state = usbd_ctl_idle;
}

static void usbd_process_eptx(usbd_device *dev, uint8_t ep) {
    int32_t _t;
    switch (dev->status.control_state) {
    case usbd_ctl_ztxdata:
    case usbd_ctl_txdata:
        _t = _MIN(dev->status.data_count, USBD_EP0_SIZE);
        ep_write(ep, dev->status.data_ptr, _t);
        dev->status.data_ptr = (uint8_t*)dev->status.data_ptr + _t;
        dev->status.data_count -= _t;
        /* if all data is not sent */
        if (0 != dev->status.data_count) break;
        /* if last packet has an EP0 size and host awaits more data ZLP should be sent */
        if (usbd_ctl_txdata == dev->status.control_state || _t != USBD_EP0_SIZE) {
            dev->status.control_state = usbd_ctl_lastdata; /* no ZLP required */
        }
        break;
    case usbd_ctl_lastdata:
        dev->status.control_state = usbd_ctl_statusout;
        break;
    case usbd_ctl_statusin:
        dev->status.control_state = usbd_ctl_idle;
        break;
    default:
        break;
    }
}

static void usbd_process_eprx(usbd_device *dev, uint8_t ep) {
    uint16_t _t;
    usbd_ctlreq *const req = (usbd_ctlreq *)USBD_CTL_BUF;
    switch (dev->status.control_state) {
    case usbd_ctl_idle:
        /* read SETUP packet, send STALL_PID if incorrect packet length */
        if (0x08 != ep_read(ep, req, USBD_CTL_MAXSIZE)) {
            usbd_stall_pid(dev, ep);
            return;
        }
        dev->status.data_ptr = req->data;
        dev->status.data_count = req->wLength;
        /* processing request with no payload data */
        if ((req->bmRequestType & USB_REQ_DEVTOHOST) || (0 == req->wLength)) break;
        /* checking available memory for DATA OUT stage */
        if (req->wLength > USBD_CTL_MAXSIZE) {
            usbd_stall_pid(dev, ep);
            return;
        }
        /* continue DATA OUT stage */
        dev->status.control_state = usbd_ctl_rxdata;
        return;
    case usbd_ctl_rxdata:
        /* receive DATA OUT packet(s) */
        _t = ep_read(ep, dev->status.data_ptr, dev->status.data_count);
        if (dev->status.data_count < _t) {
            usbd_stall_pid(dev, ep);
            return;
        } else if (dev->status.data_count != _t) {
            dev->status.data_count -= _t;
            dev->status.data_ptr = (uint8_t*)dev->status.data_ptr + _t;
            return;
        }
        break;
    case usbd_ctl_statusout:
        /* fake reading STATUS OUT */
        ep_read(ep, 0, 0);
        dev->status.control_state = usbd_ctl_idle;
        return;
    default:
        /* unexpected RX packet */
        usbd_stall_pid(dev, ep);
        return;
    }
    /* usb request received. let's handle it */
    dev->status.data_ptr = req->data;
    dev->status.data_count = USBD_CTL_MAXSIZE;
    if (usbd_process_request(dev, req) == usbd_ack) {
        if (req->bmRequestType & USB_REQ_DEVTOHOST) {
            /* return data from function */
            if (dev->status.data_count >= req->wLength) {
                dev->status.data_count = req->wLength;
                dev->status.control_state = usbd_ctl_txdata;
            } else {
                /* DATA IN packet smaller than requested; ZLP may be wanted */
                dev->status.control_state = usbd_ctl_ztxdata;
            }
            usbd_process_eptx(dev, ep | 0x80);
        } else {
            /* confirming by ZLP in STATUS_IN stage */
            ep_write(ep | 0x80, 0, 0);
            dev->status.control_state = usbd_ctl_statusin;
        }
    } else {
        usbd_stall_pid(dev, ep);
    }
}

static void usbd_process_ep0 (usbd_device *dev, uint8_t event, uint8_t ep) {
    switch (event) {
    case usbd_evt_epsetup:
        /* force switch to setup state */
        dev->status.control_state = usbd_ctl_idle;
        /* fall through */
    case usbd_evt_eprx:
        usbd_process_eprx(dev, ep);
        break;
    case usbd_evt_eptx:
        usbd_process_eptx(dev, ep);
        break;
    default:
        break;
    }
}

static void usbd_process_evt(usbd_device *dev, uint8_t evt, uint8_t ep) {
    if (evt == usbd_evt_reset) {
        usbd_process_reset(dev);
    } else {
        uint8_t ep_num = ep & 0x07;
        if (ep_num == 0) {
            usbd_process_ep0(dev, evt, ep);
        } else if (ep_num == USBD_DATA_EP && dev->status.device_cfg) {
            cdc_rx_tx(dev, evt, ep);
        }
    }
}
