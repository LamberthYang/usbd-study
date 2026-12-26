#include "iap_protocol.h"
#include "iap_crc32.h"
#include "usb_cdc_app.h"
#include <stddef.h>

typedef enum {
    PROTO_STATE_SOF0 = 0,
    PROTO_STATE_SOF1,
    PROTO_STATE_HEADER,
    PROTO_STATE_PAYLOAD,
    PROTO_STATE_CRC,
} proto_state_t;

static iap_cmd_handler_t s_handler;
static proto_state_t s_state;
static uint8_t s_hdr[4];                    /* cmd, seq, len_lo, len_hi */
static uint8_t s_hdr_idx;
static uint16_t s_payload_len;
static uint8_t s_payload[IAP_PROTO_MAX_PAYLOAD];
static uint16_t s_payload_idx;
static uint8_t s_crc_bytes[4];
static uint8_t s_crc_idx;

static void proto_reset(void)
{
    s_state = PROTO_STATE_SOF0;
    s_hdr_idx = 0U;
    s_payload_len = 0U;
    s_payload_idx = 0U;
    s_crc_idx = 0U;
}

static void proto_dispatch(void)
{
    uint32_t crc;
    uint32_t received_crc;
    iap_cmd_handler_t handler;

    crc = iap_crc32_update(0xFFFFFFFFU, s_hdr, sizeof(s_hdr));
    crc = iap_crc32_update(crc, s_payload, s_payload_len);
    crc ^= 0xFFFFFFFFU;

    received_crc = (uint32_t)s_crc_bytes[0] |
                   ((uint32_t)s_crc_bytes[1] << 8) |
                   ((uint32_t)s_crc_bytes[2] << 16) |
                   ((uint32_t)s_crc_bytes[3] << 24);

    handler = s_handler;
    if (crc == received_crc && NULL != handler) {
        uint8_t cmd = s_hdr[0];
        uint8_t seq = s_hdr[1];
        uint16_t len = s_payload_len;

        handler(cmd, seq, s_payload, len);
    }
}

static void proto_feed(uint8_t byte)
{
    switch (s_state) {
    case PROTO_STATE_SOF0:
        if (IAP_PROTO_SOF0 == byte) {
            s_state = PROTO_STATE_SOF1;
        }
        break;

    case PROTO_STATE_SOF1:
        if (IAP_PROTO_SOF1 == byte) {
            s_hdr_idx = 0U;
            s_state = PROTO_STATE_HEADER;
        } else if (IAP_PROTO_SOF0 != byte) {
            s_state = PROTO_STATE_SOF0;
        }
        break;

    case PROTO_STATE_HEADER:
        s_hdr[s_hdr_idx++] = byte;
        if (s_hdr_idx >= sizeof(s_hdr)) {
            s_payload_len = (uint16_t)((uint16_t)s_hdr[2] |
                                       ((uint16_t)s_hdr[3] << 8));
            if (s_payload_len > IAP_PROTO_MAX_PAYLOAD) {
                proto_reset();
                break;
            }
            s_payload_idx = 0U;
            s_crc_idx = 0U;
            s_state = (0U == s_payload_len) ? PROTO_STATE_CRC : PROTO_STATE_PAYLOAD;
        }
        break;

    case PROTO_STATE_PAYLOAD:
        s_payload[s_payload_idx++] = byte;
        if (s_payload_idx >= s_payload_len) {
            s_state = PROTO_STATE_CRC;
        }
        break;

    case PROTO_STATE_CRC:
        s_crc_bytes[s_crc_idx++] = byte;
        if (s_crc_idx >= sizeof(s_crc_bytes)) {
            proto_dispatch();
            proto_reset();
        }
        break;

    default:
        proto_reset();
        break;
    }
}

void iap_proto_init(iap_cmd_handler_t handler)
{
    s_handler = handler;
    proto_reset();
}

void iap_proto_task(void)
{
    uint8_t buf[64];
    uint16_t n;
    uint16_t i;

    while ((n = usb_cdc_read(buf, (uint16_t)sizeof(buf))) > 0U) {
        for (i = 0U; i < n; i++) {
            proto_feed(buf[i]);
        }
    }
}

uint8_t iap_proto_send(uint8_t cmd, uint8_t seq,
                       const uint8_t *payload, uint16_t len)
{
    static uint8_t tx_frame[IAP_PROTO_HEADER_LEN + IAP_PROTO_MAX_PAYLOAD + IAP_PROTO_CRC_LEN];
    uint16_t total;
    uint16_t i;
    uint32_t crc;

    if (len > IAP_PROTO_MAX_PAYLOAD) {
        return 0U;
    }

    tx_frame[0] = IAP_PROTO_SOF0;
    tx_frame[1] = IAP_PROTO_SOF1;
    tx_frame[2] = cmd;
    tx_frame[3] = seq;
    tx_frame[4] = (uint8_t)(len & 0xFFU);
    tx_frame[5] = (uint8_t)(len >> 8);

    for (i = 0U; i < len; i++) {
        tx_frame[IAP_PROTO_HEADER_LEN + i] = payload[i];
    }

    crc = iap_crc32_calc(&tx_frame[2], (uint32_t)(4U + len));
    i = (uint16_t)(IAP_PROTO_HEADER_LEN + len);
    tx_frame[i]      = (uint8_t)(crc & 0xFFU);
    tx_frame[i + 1U] = (uint8_t)((crc >> 8) & 0xFFU);
    tx_frame[i + 2U] = (uint8_t)((crc >> 16) & 0xFFU);
    tx_frame[i + 3U] = (uint8_t)((crc >> 24) & 0xFFU);

    total = (uint16_t)(i + IAP_PROTO_CRC_LEN);
    return (total == usb_cdc_write(tx_frame, total)) ? 1U : 0U;
}
