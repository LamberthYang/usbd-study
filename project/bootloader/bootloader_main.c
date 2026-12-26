/*!
    \file    bootloader_main.c
    \brief   USB CDC OTA Bootloader

    启动流程：
      1. 读取 IAP 信息页，检查升级请求和 App 合法性（向量表 + 整包 CRC32）；
         合法且没有升级请求 -> 直接跳转 App；
      2. 否则初始化 USB CDC，进入升级模式，通过串口协议接收新固件，
         按页擦除/按字写入 App 区，整包 CRC 校验通过后写信息页；
      3. 收到 RESET 命令并确认应答发完后软复位，重新从第 1 步跳转 App。
*/

#include "gd32f30x.h"
#include "usb_cdc_app.h"
#include "iap_config.h"
#include "iap_protocol.h"
#include "iap_flash.h"
#include "iap_crc32.h"
#include <string.h>

static uint8_t s_session_active;
static uint32_t s_expected_size;
static uint32_t s_expected_crc;
static uint32_t s_expected_version;
static uint32_t s_received;
static uint8_t s_reset_pending;

static uint32_t boot_get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void boot_put_le32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value & 0xFFU);
    p[1] = (uint8_t)((value >> 8) & 0xFFU);
    p[2] = (uint8_t)((value >> 16) & 0xFFU);
    p[3] = (uint8_t)((value >> 24) & 0xFFU);
}

static void boot_reply_status(uint8_t cmd, uint8_t seq, uint8_t status)
{
    uint8_t payload[1];

    payload[0] = status;
    (void)iap_proto_send((uint8_t)(cmd | IAP_CMD_REPLY_FLAG), seq, payload, 1U);
}

static void boot_reply_info(uint8_t cmd, uint8_t seq)
{
    iap_info_t info;
    uint8_t reply[18];

    iap_info_read(&info);
    reply[0] = IAP_OK;
    reply[1] = IAP_ROLE_BOOTLOADER;
    if (IAP_INFO_MAGIC == info.magic) {
        boot_put_le32(&reply[2], info.app_size);
        boot_put_le32(&reply[6], info.app_crc32);
        boot_put_le32(&reply[10], info.app_version);
    } else {
        boot_put_le32(&reply[2], 0U);
        boot_put_le32(&reply[6], 0U);
        boot_put_le32(&reply[10], 0U);
    }
    boot_put_le32(&reply[14], IAP_PROTO_VERSION);
    (void)iap_proto_send((uint8_t)(cmd | IAP_CMD_REPLY_FLAG), seq, reply, 18U);
}

/* 把一段连续数据写到 App 区的 offset 处；每次到达新页起始地址时先擦除该页 */
static uint8_t boot_program_chunk(uint32_t offset, const uint8_t *data, uint32_t len)
{
    uint32_t addr = IAP_APP_ADDR + offset;
    uint32_t remaining = len;
    const uint8_t *src = data;

    while (remaining > 0U) {
        uint32_t page_offset = addr & (IAP_PAGE_SIZE - 1U);
        uint32_t seg = IAP_PAGE_SIZE - page_offset;

        if (seg > remaining) {
            seg = remaining;
        }
        if (0U == page_offset) {
            if (!iap_flash_erase_page(addr)) {
                return 0U;
            }
        }
        if (!iap_flash_program_words(addr, src, seg)) {
            return 0U;
        }

        addr += seg;
        src += seg;
        remaining -= seg;
    }
    return 1U;
}

static void bootloader_handler(uint8_t cmd, uint8_t seq,
                               const uint8_t *payload, uint16_t len)
{
    switch (cmd) {
    case IAP_CMD_PING: {
        uint8_t reply[2];
        reply[0] = IAP_OK;
        reply[1] = IAP_ROLE_BOOTLOADER;
        (void)iap_proto_send((uint8_t)(cmd | IAP_CMD_REPLY_FLAG), seq, reply, 2U);
        break;
    }

    case IAP_CMD_GET_INFO:
        boot_reply_info(cmd, seq);
        break;

    case IAP_CMD_BEGIN: {
        uint32_t size;
        uint32_t crc;
        uint32_t version;

        if (12U != len) {
            boot_reply_status(cmd, seq, IAP_ERR_PARAM);
            break;
        }
        size = boot_get_le32(&payload[0]);
        crc = boot_get_le32(&payload[4]);
        version = boot_get_le32(&payload[8]);

        if ((size < 8U) || (size > IAP_APP_SIZE) || (0U != (size & 3U))) {
            boot_reply_status(cmd, seq, IAP_ERR_PARAM);
            break;
        }

        s_expected_size = size;
        s_expected_crc = crc;
        s_expected_version = version;
        s_received = 0U;
        s_session_active = 1U;
        boot_reply_status(cmd, seq, IAP_OK);
        break;
    }

    case IAP_CMD_DATA: {
        uint32_t offset;
        uint32_t data_len;

        if (0U == s_session_active) {
            boot_reply_status(cmd, seq, IAP_ERR_STATE);
            break;
        }
        if (len < 8U) {
            boot_reply_status(cmd, seq, IAP_ERR_PARAM);
            break;
        }

        offset = boot_get_le32(&payload[0]);
        data_len = (uint32_t)len - 4U;

        if ((data_len > IAP_PROTO_DATA_MAX) || (0U != (data_len & 3U))) {
            boot_reply_status(cmd, seq, IAP_ERR_PARAM);
            break;
        }
        if ((offset > s_expected_size) ||
            (data_len > (s_expected_size - offset))) {
            boot_reply_status(cmd, seq, IAP_ERR_RANGE);
            break;
        }

        if (offset < s_received) {
            /* 主机因超时重发已经收过的包：内容完全相同则直接 ACK */
            if ((offset + data_len) == s_received) {
                boot_reply_status(cmd, seq, IAP_OK);
            } else {
                boot_reply_status(cmd, seq, IAP_ERR_RANGE);
            }
            break;
        }
        if (offset != s_received) {
            boot_reply_status(cmd, seq, IAP_ERR_RANGE);
            break;
        }

        if (!boot_program_chunk(offset, &payload[4], data_len)) {
            s_session_active = 0U;
            boot_reply_status(cmd, seq, IAP_ERR_FLASH);
            break;
        }

        s_received += data_len;
        boot_reply_status(cmd, seq, IAP_OK);
        break;
    }

    case IAP_CMD_ABORT:
        s_session_active = 0U;
        boot_reply_status(cmd, seq, IAP_OK);
        break;

    case IAP_CMD_END: {
        iap_info_t info;
        uint32_t crc;

        if (0U == s_session_active) {
            boot_reply_status(cmd, seq, IAP_ERR_STATE);
            break;
        }
        if (s_received != s_expected_size) {
            boot_reply_status(cmd, seq, IAP_ERR_VERIFY);
            break;
        }

        /* 回读 App 区重新计算 CRC32，确认 Flash 写入正确 */
        crc = iap_crc32_calc((const uint8_t *)IAP_APP_ADDR, s_expected_size);
        if (crc != s_expected_crc) {
            s_session_active = 0U;
            boot_reply_status(cmd, seq, IAP_ERR_VERIFY);
            break;
        }

        memset(&info, 0, sizeof(info));
        info.magic = IAP_INFO_MAGIC;
        info.request = IAP_INFO_REQUEST_NONE;
        info.app_size = s_expected_size;
        info.app_crc32 = s_expected_crc;
        info.app_version = s_expected_version;

        if (!iap_info_write(&info)) {
            s_session_active = 0U;
            boot_reply_status(cmd, seq, IAP_ERR_FLASH);
            break;
        }

        s_session_active = 0U;
        boot_reply_status(cmd, seq, IAP_OK);
        break;
    }

    case IAP_CMD_RESET:
        boot_reply_status(cmd, seq, IAP_OK);
        s_reset_pending = 1U;
        break;

    default:
        boot_reply_status(cmd, seq, IAP_ERR_CMD);
        break;
    }
}

/* 跳转到 App（此路径只在刚上电、尚未初始化 USB 时调用） */
static void bootloader_jump_to_app(void)
{
    uint32_t sp = *(volatile uint32_t *)IAP_APP_ADDR;
    uint32_t reset = *(volatile uint32_t *)(IAP_APP_ADDR + 4U);
    uint32_t i;

    __disable_irq();

    SysTick->CTRL = 0U;
    for (i = 0U; i < 8U; i++) {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }

    nvic_vector_table_set(NVIC_VECTTAB_FLASH, IAP_APP_OFFSET);
    __DSB();
    __ISB();

    /* 注意：不能写 __set_MSP(sp) 然后再调用函数/访问局部变量。
       编译器把 reset 等局部变量保存在栈上，切换 MSP 之后再按 [sp,#offset]
       读取会从 App 的新栈读到垃圾值，导致跳到错误地址（App 永远起不来）。
       这里用一段内联汇编：先把 sp/reset 放进寄存器，一次完成 MSP 设置、
       开中断和跳转。 */
    __ASM volatile (
        "msr    msp, %0     \n"
        "cpsie  i           \n"
        "bx     %1          \n"
        :
        : "r" (sp), "r" (reset)
        : "memory"
    );

    for (;;) {
    }
}

int main(void)
{
    iap_info_t info;

    iap_info_read(&info);
    if (iap_app_is_valid(&info)) {
        bootloader_jump_to_app();
    }

    /* 需要升级（App 请求或 App 无效）：留在 Bootloader 等待主机 */
    usb_cdc_init();
    iap_proto_init(bootloader_handler);

    for (;;) {
        usb_cdc_task();
        iap_proto_task();

        if ((0U != s_reset_pending) && (1U == usb_cdc_tx_idle())) {
            /* 让主机看到 USB 断开，复位跳转 App 后重新枚举 */
            usb_cdc_disconnect();
            NVIC_SystemReset();
        }
    }
}
