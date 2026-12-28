# Vendored: usb_host_uvc 2.6.0, patched

Espressif's USB Host UVC driver, from the component registry's `espressif/usb_host_uvc` 2.6.0
([esp-usb](https://github.com/espressif/esp-usb) `host/class/uvc/usb_host_uvc` at commit
`516d55da0b051843f50eb36cbc7b9c9dda453a53`), without its docs, examples and tests. Apache-2.0
(LICENSE). The commit that added this copy has it unchanged; `git log -p -- components/usb_host_uvc`
shows the patch on top.

## Why a copy

Bulk streams whose payloads end without a short packet lose their framing. A MacroSilicon MS2130
HDMI capture dongle (seen as 345f:2130 "Guermok USB2 Video") streams MJPEG over a bulk endpoint
(MPS 512) in payloads of `dwMaxPayloadTransferSize` = 15360 bytes, a multiple of 512, so a full
payload ends without a short packet. The driver reads 2048-byte transfers and takes only a short
transfer as the end of a payload, so the next payload's 12-byte header was copied into the frame:
every 1080p frame carried three headers inside its JPEG data. Every frame decoded with errors, and
whenever a header's timestamp held 0xFF the JPEG decoders stopped at a bogus marker.

## The patch (marked "Sentinel KVM patch" in the code)

- `uvc_control.c`: keep the committed `dwMaxPayloadTransferSize` in the stream.
- `uvc_host.c`: keep the streaming endpoint's MPS; reset the payload count when streaming starts.
- `uvc_bulk.c`: the state machine moved unchanged into `bulk_packet()`, which runs a piece of a
  transfer and is told whether the piece ends a payload. When the payload size is a multiple of the
  MPS, `bulk_counted()` counts each payload's bytes and cuts transfers where a payload ends, so
  every header is parsed as a header wherever it falls. A short transfer still ends a payload. If no
  valid header is where one is due, counting stops (the frame is dropped) until the next short
  transfer brings the count back in step. Streams whose payload size is not a multiple of the MPS
  take the old path.
- `uvc_bulk.c`, also on the old path: a piece that starts with a header and ends its payload leaves
  the state machine expecting a header next (it expected plain data, which appended the next
  header to the frame).

## A second patch: a camera that stops answering (marked "Sentinel patch")

`uvc_host_usb_ctrl()` gave up on a control request after 5 s but left it in flight. Closing the device then hit
`assert(num_ctrl_xfers_inflight == 0)` in `usbh_dev_close()` (espressif/usb 1.6.1), and when the request came back
its semaphore was one ahead, so every later request ended before it had run. A client cannot end a request on
endpoint 0 itself: `usb_host_endpoint_halt()` refuses that endpoint.

- `uvc_host.c`: the driver keeps track of the request that timed out. Until it is back, other control requests fail
  at once with `ESP_ERR_TIMEOUT`, and its semaphore is taken before the next one is sent.
- `uvc_host.c`: closing the device waits up to 1 s for the request. After that the device stays open in the USB host
  library, and the callback closes it when the request comes back: when the camera answers after all, or is unplugged.
- `uvc_host_uninstall()` returns `ESP_ERR_NOT_FINISHED` while such a request is out.

Tested by `tests/host/test_uvc_ctrl.c`. Not reported upstream.

## Upstream

The first patch: [espressif/esp-usb#651](https://github.com/espressif/esp-usb/issues/651) reports the same
bug (a UGREEN card with 16384-byte payloads); our comment there adds the MS2130 and the edge cases
that came up in review (a ZLP after a payload that counted out, resynchronising on a short
transfer). Espressif acknowledged it on 2026-11-16.

To drop the copy when upstream fixes this: delete this directory, add
`espressif/usb_host_uvc: "<version>"` back to `apps/kvm/main/idf_component.yml`, remove
`usb_host_uvc` from `apps/kvm/main/CMakeLists.txt` (the registry dependency is required
implicitly), and check an MS2130's frames decode cleanly (`tools/usbdesc.py` shows its payload size).
