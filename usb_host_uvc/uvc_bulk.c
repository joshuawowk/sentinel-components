/*
 * SPDX-FileCopyrightText: 2024-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdbool.h>
#include <string.h> // For memcpy

#include "esp_log.h"

#include "uvc_stream.h" // For uvc_host_stream_pause()
#include "uvc_types_priv.h"
#include "uvc_check_priv.h"
#include "uvc_frame_priv.h"
#include "uvc_critical_priv.h"

static const char *TAG = "uvc-bulk";

static void bulk_complete_frame(uvc_stream_t *uvc_stream)
{
    // Clear the current frame before invoking the callback so no later packet can append to it.
    UVC_ENTER_CRITICAL();
    uvc_host_frame_t *this_frame = uvc_stream->dynamic.current_frame;
    uvc_stream->dynamic.current_frame = NULL;

    const bool invoke_fb_callback = (uvc_stream->dynamic.streaming && uvc_stream->constant.frame_cb && this_frame &&
                                     !uvc_stream->single_thread.skip_current_frame);
    UVC_EXIT_CRITICAL();

    bool return_frame = true;
    if (invoke_fb_callback) {
        return_frame = uvc_stream->constant.frame_cb(this_frame, uvc_stream->constant.cb_arg);
    }
    if (this_frame && return_frame) {
        uvc_host_frame_return(uvc_stream, this_frame);
    }
}

static void bulk_add_frame_data(uvc_stream_t *uvc_stream, const uint8_t *data, size_t data_len)
{
    if (uvc_stream->single_thread.skip_current_frame || data_len == 0) {
        return;
    }

    uvc_host_frame_t *current_frame = UVC_ATOMIC_LOAD(uvc_stream->dynamic.current_frame);
    if (!current_frame) {
        ESP_LOGE(TAG, "missing current frame while appending bulk payload");
        uvc_stream->single_thread.skip_current_frame = true;
        return;
    }

    esp_err_t ret = uvc_frame_add_data(current_frame, data, data_len);
    if (ret != ESP_OK) {
        // Frame buffer overflow
        uvc_stream->single_thread.skip_current_frame = true;

        // Inform the user about the overflow
        uvc_host_stream_callback_t stream_cb = uvc_stream->constant.stream_cb;
        if (stream_cb) {
            const uvc_host_stream_event_data_t event = {
                .type = UVC_HOST_FRAME_BUFFER_OVERFLOW,
            };
            stream_cb(&event, uvc_stream->constant.cb_arg);
        }
    }
}

/**
 * @brief Run one piece of Bulk data through the SoF/Data/EoF state machine.
 *
 * Originally the body of bulk_transfer_callback(), where a piece was always a whole USB transfer
 * and a payload ended with a short transfer. Sentinel KVM patch: a piece can also be part of a
 * transfer (bulk_counted() cuts transfers where a payload ends), and `payload_end` says whether
 * the piece ends a payload, so that the next piece is read as a payload header.
 *
 * @param[in] uvc_stream  Stream
 * @param[in] payload     Data of this piece
 * @param[in] payload_len Its length
 * @param[in] payload_end True if the piece ends a payload (a short transfer, or the payload size counted out)
 */
static void bulk_packet(uvc_stream_t *uvc_stream, const uint8_t *const payload, const size_t payload_len, const bool payload_end)
{
    // In BULK implementation, 'payload' is a constant pointer to constant data,
    // meaning both the pointer and the data it points to cannot be changed.
    // This contrasts with the ISOC implementation, where 'payload' is a variable
    // pointer and is increased after every ISOC packet processing
    const uint8_t *payload_data  = payload;
    size_t payload_data_len      = payload_len;

    // Note for developers:
    // The order of SoF, Data, and EoF handling is intentional and represents a workaround for detecting EoF in the Bulk stream.
    // Normally, a complete Sample transfer includes two short packets: one marking the last data packet and another with the EoF header.
    // However, if the last data packet has a size equal to the Maximum Packet Size (MPS), there is no zero-length packet between the data and the EoF header.
    // Consequently, it becomes impossible to distinguish between the last data packet and the EoF header.
    // To address this, the hack discards all frames whose last data packet has the MPS size.
    switch (uvc_stream->single_thread.next_bulk_packet) {
    case UVC_STREAM_BULK_PACKET_SOF: {
label_sof:
        const uvc_payload_header_t *payload_header = (const uvc_payload_header_t *)payload;
        // Validate header before accessing it
        if (!uvc_frame_payload_header_validate(payload_header, payload_len)) {
            ESP_LOGW(TAG, "invalid UVC payload header, %02x, %02x, len:%d", payload[0], payload[1], (int)payload_len);
            uvc_stream->single_thread.skip_current_frame = true;
            goto skip_sof;
        }

        // We detected start of new frame. Update Frame ID and start fetching this frame
        uvc_stream->single_thread.current_frame_id   = payload_header->bmHeaderInfo.frame_id;
        uvc_stream->single_thread.skip_current_frame = payload_header->bmHeaderInfo.error; // Check for error flag
        payload_data     += payload_header->bHeaderLength; // Pointer arithmetic!
        payload_data_len -= payload_header->bHeaderLength;

        if (payload_data_len == 0) {
            // This is a zero-length packet, skip it
            ESP_LOGD(TAG, "zero-length packet, skipping");
            goto skip_sof;
        }

        // Drop frame if device signals error in header
        if (payload_header->bmHeaderInfo.error) {
            ESP_LOGW(TAG, "frame error flag set");
            uvc_stream->single_thread.skip_current_frame = true;
            goto skip_sof;
        }

        // Check mjpeg frame start
        if (uvc_stream->dynamic.vs_format.format == UVC_VS_FORMAT_MJPEG &&
                (payload_data[0] != JPEG_MARKER || payload_data[1] != JPEG_SOI)) {
            // We received frame with invalid frame, skip this frame
            uvc_stream->single_thread.skip_current_frame = true;
            ESP_LOGW(TAG, "invalid MJPEG SOI");
            goto skip_sof;
        }

        // Get free frame buffer for this new frame
        UVC_ENTER_CRITICAL();
        const bool need_new_frame = (uvc_stream->dynamic.streaming && !uvc_stream->dynamic.current_frame);
        if (need_new_frame) {
            UVC_EXIT_CRITICAL();
            uvc_stream->dynamic.current_frame = uvc_frame_get_empty(uvc_stream);
            if (uvc_stream->dynamic.current_frame == NULL) {
                // There is no free frame buffer now, skipping this frame
                uvc_stream->single_thread.skip_current_frame = true;

                // Inform the user about the underflow
                uvc_host_stream_callback_t stream_cb = uvc_stream->constant.stream_cb;
                if (stream_cb) {
                    const uvc_host_stream_event_data_t event = {
                        .type = UVC_HOST_FRAME_BUFFER_UNDERFLOW,
                    };
                    stream_cb(&event, uvc_stream->constant.cb_arg);
                }
            }
        } else {
            // We received SoF but current_frame is not NULL: We missed EoF - reset the frame buffer
            uvc_frame_reset(uvc_stream->dynamic.current_frame);
            UVC_EXIT_CRITICAL();
        }
skip_sof:
        uvc_stream->single_thread.next_bulk_packet = UVC_STREAM_BULK_PACKET_DATA;
        __attribute__((fallthrough));  // Fall through! There can be data after SoF!
    }
    case UVC_STREAM_BULK_PACKET_DATA: {
        // Add received data to frame buffer
        bulk_add_frame_data(uvc_stream, payload_data, payload_data_len);

        // We got short packet in data section, this packet is EoF
        if (payload_end) {
            uvc_stream->single_thread.next_bulk_packet = UVC_STREAM_BULK_PACKET_EOF;
        }
        break;
    }
    case UVC_STREAM_BULK_PACKET_EOF: {
        uvc_stream->single_thread.next_bulk_packet = UVC_STREAM_BULK_PACKET_SOF;
        const uvc_payload_header_t *payload_header = (const uvc_payload_header_t *)payload;

        // Validate header before accessing it
        if (!uvc_frame_payload_header_validate(payload_header, payload_len)) {
            ESP_LOGD(TAG, "invalid UVC payload header in EOF, %02x, %02x, len:%d", payload[0], payload[1], (int)payload_len);
            uvc_stream->single_thread.skip_current_frame = true;
            break;
        }

        uvc_stream->single_thread.skip_current_frame |= payload_header->bmHeaderInfo.error; // Check for error flag
        const bool start_of_frame = (uvc_stream->single_thread.current_frame_id != payload_header->bmHeaderInfo.frame_id);

        if (!start_of_frame && payload_header->bmHeaderInfo.end_of_frame == false && payload_data_len > 0) {
            // This is not the end of frame, we collect more data
            uvc_stream->single_thread.next_bulk_packet = UVC_STREAM_BULK_PACKET_DATA;
            bulk_add_frame_data(uvc_stream, payload_data + payload_header->bHeaderLength, payload_data_len - payload_header->bHeaderLength);
            if (payload_end) {
                // Sentinel KVM patch: this payload ended in this piece too, so the next piece is a header again
                uvc_stream->single_thread.next_bulk_packet = UVC_STREAM_BULK_PACKET_EOF;
            }
            break;
        }

        bulk_complete_frame(uvc_stream);

        if (start_of_frame && payload_header->bHeaderLength < payload_data_len) {
            // If the frame ID has changed and this packet contains more data,
            // we assume that this is a new frame and we should start processing it.
            uvc_stream->single_thread.current_frame_id = payload_header->bmHeaderInfo.frame_id;
            goto label_sof;
        }
        break;

    }
    default: abort();
    }
}

/**
 * @brief Sentinel KVM patch: cut a Bulk transfer where payloads end.
 *
 * A payload of exactly dwMaxPayloadTransferSize bytes ends without a short packet when that size is a
 * multiple of the endpoint's MPS. The next payload then follows in the same transfer and its header can
 * be anywhere in it: the MacroSilicon MS2130 sends 15360-byte payloads, and with 2048-byte transfers its
 * 12-byte headers ended up inside the JPEG data (every frame broken). Count the bytes of each payload,
 * cut transfers where one ends and run each piece through the state machine. A short transfer still ends
 * a payload. Where a header is due but none is there, counting stops until the next short transfer
 * (which ends a payload, so the count is in step again) and the frame is dropped.
 */
static void bulk_counted(uvc_stream_t *uvc_stream, const uint8_t *data, size_t len, bool short_xfer, uint32_t max_payload)
{
    if (len == 0) {
        if (uvc_stream->single_thread.bulk_payload_left == 0 &&
                uvc_stream->single_thread.next_bulk_packet == UVC_STREAM_BULK_PACKET_EOF) {
            // A zero-length packet after a payload that already counted out: nothing ends here
            return;
        }
        // A zero-length packet ends the payload that the previous transfer ended with
        uvc_stream->single_thread.bulk_payload_left = 0;
        bulk_packet(uvc_stream, data, 0, true);
        return;
    }
    while (len > 0) {
        uint32_t left = uvc_stream->single_thread.bulk_payload_left;
        if (left == 0) {
            // A new payload starts here, with its header
            if (!uvc_frame_payload_header_validate((const uvc_payload_header_t *)data, len)) {
                ESP_LOGW(TAG, "no payload header where one was due (%02x %02x); resynchronising", data[0], data[1]);
                // A short transfer ends a payload, so after this one the count is in step again
                uvc_stream->single_thread.bulk_count_off = !short_xfer;
                uvc_stream->single_thread.skip_current_frame = true;
                bulk_packet(uvc_stream, data, len, short_xfer);
                return;
            }
            left = max_payload;
        }
        const size_t take = left < len ? left : len;
        const bool ends = (take == left) || (short_xfer && take == len);
        uvc_stream->single_thread.bulk_payload_left = ends ? 0 : left - (uint32_t)take;
        bulk_packet(uvc_stream, data, take, ends);
        data += take;
        len -= take;
    }
}

/**
 * @brief Callback function for handling Bulk USB transfers from a UVC camera.
 *
 * This function processes Bulk transfer packets, managing frame data according to a state machine. The characteristics
 * and requirements of Bulk transfers are as follows:
 *
 * - **CRC Included**: Ensures no errors in frame data.
 * - **ACK Mechanism**: Missed packets are retransmitted, ensuring reliable data delivery.
 * - **Packet Headers**: Not all packets contain headers; the end of a transfer is indicated by a short packet
 *   (less than the maximum packet size), and the next packet usually contains a header.
 *
 * To process these packets, a state machine is implemented to track the next expected Bulk packet type:
 * - Start of Frame (SoF), usually followed by data packets in the same transfer
 * - Data packets (no header)
 * - End of Frame (EoF)
 *
 * The function handles USB transfer statuses, manages frame buffers, and invokes user-defined callbacks for
 * completed frames.
 *
 * @param[in] transfer Pointer to the completed USB transfer structure.
 */
void bulk_transfer_callback(usb_transfer_t *transfer)
{
    ESP_LOGD(TAG, "%s", __FUNCTION__);
    uvc_stream_t *uvc_stream = (uvc_stream_t *)transfer->context;

    // Check USB transfer status
    switch (transfer->status) {
    case USB_TRANSFER_STATUS_COMPLETED:
        break;
    case USB_TRANSFER_STATUS_NO_DEVICE:
    case USB_TRANSFER_STATUS_CANCELED:
    case USB_TRANSFER_STATUS_ERROR:
    case USB_TRANSFER_STATUS_OVERFLOW:
    case USB_TRANSFER_STATUS_STALL:
        // On Bulk errors we stop the stream
        //@todo Stall, error and overflow errors should be propagated to the user
        ESP_ERROR_CHECK(uvc_host_stream_pause(uvc_stream)); // This should never fail
        break;
    case USB_TRANSFER_STATUS_TIMED_OUT:
    case USB_TRANSFER_STATUS_SKIPPED: // Should never happen to BULK transfer
    default:
        assert(false);
    }

    if (!UVC_ATOMIC_LOAD(uvc_stream->dynamic.streaming)) {
        return; // If the streaming was turned off, we don't have to do anything
    }

    const bool short_xfer = transfer->data_buffer_size > transfer->actual_num_bytes;
    // Sentinel KVM patch: count payloads when a full one can end without a short packet
    const uint32_t max_payload = uvc_stream->dynamic.dwMaxPayloadTransferSize;
    const uint16_t mps = uvc_stream->constant.wMaxPacketSize;
    const bool count = max_payload && mps && (max_payload % mps) == 0;
    if (count && !uvc_stream->single_thread.bulk_count_off) {
        bulk_counted(uvc_stream, transfer->data_buffer, transfer->actual_num_bytes, short_xfer, max_payload);
    } else {
        bulk_packet(uvc_stream, transfer->data_buffer, transfer->actual_num_bytes, short_xfer);
        if (short_xfer) {
            // A short transfer ends a payload: a header is next, the count is in step again
            uvc_stream->single_thread.bulk_count_off = false;
            uvc_stream->single_thread.bulk_payload_left = 0;
        }
    }

    if (UVC_ATOMIC_LOAD(uvc_stream->dynamic.streaming)) {
        usb_host_transfer_submit(transfer); // Restart the transfer
    }
}
