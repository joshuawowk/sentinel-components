# sapp_usbhid: USB-C as a keyboard and mouse

The Tab5 as a USB HID device on USB-C: boot keyboard, relative and absolute pointer, media and
power keys, and an optional CDC-ACM console. TinyUSB runs on the P4's OTG FS controller, which
`sapp_usb_c_to_otg()` (sapp_core) moves onto the USB-C PHY; going back to the USB-Serial-JTAG
console is a restart of the app.

From Sentinel KVM's `main/usb_dev.c` and `main/hid_keys.c` (same author and license), so that every
app that is a HID device uses one copy. Changes from KVM's version:

- `kvm_*` calls are `hid_*`; `usbdev_init()` is `usbhid_init(const usbhid_cfg_t *)`.
- KVM's "no network yet: stay the console" rule is the `stay_console` callback, which KVM supplies.
- Product string, product IDs and the default boot mode come from `usbhid_cfg_t`.
- `usbhid_nudge(px)` sends one jiggle on demand, for apps that schedule nudges themselves.

A third mode makes USB-C a FIDO security key's interface (usage page 0xF1D0, 64-byte reports both ways): `usbdev_enter_fido()` with a callback for
what the computer sends, `usbhid_fido_send()` for the answers. The component only carries the reports; CTAPHID and CTAP2 are the app's (Sentinel Vault).
No setting and no console command leads to it, and it ends with a restart of the app. On Linux, systemd's own rules (`60-fido-id.rules`, `70-uaccess.rules`)
give the logged-in user access to it.

API and settings: `include/sapp_usbhid.h`. US-layout key mapping: `include/hid_keys.h`, unit-tested
on the PC in `tests/host`.

## sdkconfig

```
CONFIG_TINYUSB_HID_COUNT=3
CONFIG_TINYUSB_CDC_ENABLED=y
CONFIG_TINYUSB_CDC_COUNT=1
CONFIG_TINYUSB_CDC_RX_BUFSIZE=512
CONFIG_TINYUSB_CDC_TX_BUFSIZE=2048
CONFIG_TINYUSB_SUSPEND_CALLBACK=y
CONFIG_TINYUSB_RESUME_CALLBACK=y
CONFIG_TINYUSB_MSC_ENABLED=n
CONFIG_TINYUSB_MODE_SLAVE=y
```

Slave (IRQ) mode, not Buffer DMA: with DMA the first HID report damaged the heap on the P4.
