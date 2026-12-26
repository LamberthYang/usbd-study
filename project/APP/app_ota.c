#include "gd32f30x.h"
#include "FreeRTOS.h"
#include "task.h"
#include "usb_cdc_app.h"
#include "iap_protocol.h"
#include "iap_flash.h"
#include "app_ota.h"

#define APP_OTA_REBOOT_TIMEOUT_MS   500U

static uint8_t s_reboot_pending;
static TickType_t s_reboot_start_tick;

static void app_ota_put_le32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)(value & 0xFFU);
    dst[1] = (uint8_t)((value >> 8) & 0xFFU);
    dst[2] = (uint8_t)((value >> 16) & 0xFFU);
    dst[3] = (uint8_t)((value >> 24) & 0xFFU);
}

static void app_ota_reply_status(uint8_t cmd, uint8_t seq, uint8_t status)
{
    uint8_t payload[1];

    payload[0] = status;
    (void)iap_proto_send((uint8_t)(cmd | IAP_CMD_REPLY_FLAG), seq, payload, 1U);
}

static void app_ota_handler(uint8_t cmd, uint8_t seq,
                            const uint8_t *payload, uint16_t len)
{
    (void)payload;
    (void)len;

    switch (cmd) {
    case IAP_CMD_PING: {
        uint8_t reply[2];
        reply[0] = IAP_OK;
        reply[1] = IAP_ROLE_APP;
        (void)iap_proto_send((uint8_t)(cmd | IAP_CMD_REPLY_FLAG), seq, reply, 2U);
        break;
    }

    case IAP_CMD_GET_INFO: {
        iap_info_t info;
        uint8_t reply[18];

        iap_info_read(&info);
        reply[0] = IAP_OK;
        reply[1] = IAP_ROLE_APP;
        if (IAP_INFO_MAGIC == info.magic) {
            app_ota_put_le32(&reply[2], info.app_size);
            app_ota_put_le32(&reply[6], info.app_crc32);
            app_ota_put_le32(&reply[10], info.app_version);
        } else {
            app_ota_put_le32(&reply[2], 0U);
            app_ota_put_le32(&reply[6], 0U);
            app_ota_put_le32(&reply[10], 0U);
        }
        app_ota_put_le32(&reply[14], IAP_PROTO_VERSION);
        (void)iap_proto_send((uint8_t)(cmd | IAP_CMD_REPLY_FLAG), seq, reply, 18U);
        break;
    }

    case IAP_CMD_ENTER_BOOT:
        if (!iap_info_set_request(IAP_INFO_REQUEST_BOOT)) {
            app_ota_reply_status(cmd, seq, IAP_ERR_FLASH);
            break;
        }
        app_ota_reply_status(cmd, seq, IAP_OK);
        s_reboot_pending = 1U;
        s_reboot_start_tick = xTaskGetTickCount();
        break;

    default:
        app_ota_reply_status(cmd, seq, IAP_ERR_CMD);
        break;
    }
}

void app_ota_init(void)
{
    s_reboot_pending = 0U;
    iap_proto_init(app_ota_handler);
}

void app_ota_task(void)
{
    iap_proto_task();

    if (0U != s_reboot_pending) {
        if ((1U == usb_cdc_tx_idle()) ||
            ((xTaskGetTickCount() - s_reboot_start_tick) > pdMS_TO_TICKS(APP_OTA_REBOOT_TIMEOUT_MS))) {
            /* 让主机看到 USB 断开，复位进 Bootloader 后重新枚举 */
            usb_cdc_disconnect();
            NVIC_SystemReset();
        }
    }
}
