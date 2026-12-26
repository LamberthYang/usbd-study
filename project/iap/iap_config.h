/*!
    \file    iap_config.h
    \brief   USB CDC OTA(IAP) 公共定义：Flash 分区、信息页、协议帧格式

    Flash 分区（GD32F303RE：512KB Flash，页大小 2KB）：

        0x08000000 ~ 0x08007FFF   32KB    Bootloader
        0x08008000 ~ 0x0807F7FF   478KB   App（IROM1: 0x08008000 / 0x77800）
        0x0807F800 ~ 0x0807FFFF   2KB     IAP 信息页（升级请求、App 大小/CRC/版本）

    串口协议帧（多字节均为小端）：

        SOF0  SOF1 | CMD | SEQ | LEN_L LEN_H | PAYLOAD[LEN] | CRC32[4]
        0xAA  0x55                                     CRC32 覆盖 CMD..PAYLOAD

    应答帧：CMD 的最高位(0x80)置 1，SEQ 与请求相同，
            PAYLOAD[0] 为状态码 iap_status_t，其后为命令相关数据。

    命令：
        PING       (0x01) 无请求数据；应答 [status, role]
        GET_INFO   (0x02) 无请求数据；应答 [status, role,
                          app_size(4), app_crc32(4), app_version(4)]
        ENTER_BOOT (0x03) App 专用：写升级请求标志并复位进入 Bootloader
        BEGIN      (0x10) Bootloader 专用；请求 [size(4), crc32(4), version(4)]
        DATA       (0x11) Bootloader 专用；请求 [offset(4), data(N)]，
                          N 必须是 4 的倍数，最大 IAP_PROTO_DATA_MAX
        ABORT      (0x12) 取消当前下载会话
        END        (0x20) 结束并校验整包（Bootloader 回读 App 区计算 CRC32）
        RESET      (0x21) 应答后软复位
*/

#ifndef __IAP_CONFIG_H
#define __IAP_CONFIG_H

#include <stdint.h>

/* ---------- Flash 分区 ---------- */
#define IAP_FLASH_BASE          0x08000000U
#define IAP_PAGE_SIZE           2048U           /* GD32F30x HD（GD32F303）Flash 页大小 2KB */

#define IAP_BOOT_ADDR           0x08000000U
#define IAP_BOOT_SIZE           0x00008000U     /* 32KB */

#define IAP_APP_ADDR            0x08008000U
#define IAP_APP_SIZE            0x00077800U     /* 478KB */
#define IAP_APP_OFFSET          (IAP_APP_ADDR - IAP_FLASH_BASE)

#define IAP_INFO_ADDR           0x0807F800U

#define IAP_SRAM_BASE           0x20000000U
#define IAP_SRAM_SIZE           0x00010000U     /* 64KB */

/* ---------- IAP 信息页 ---------- */
#define IAP_INFO_MAGIC          0x49415031U     /* 'IAP1' */
#define IAP_INFO_REQUEST_NONE   0U
#define IAP_INFO_REQUEST_BOOT   1U

typedef struct {
    uint32_t magic;             /* IAP_INFO_MAGIC 表示信息有效 */
    uint32_t request;           /* 1 = App 请求进入 Bootloader */
    uint32_t app_size;          /* App 镜像大小（4 字节对齐，含末尾填充） */
    uint32_t app_crc32;         /* App 镜像 CRC32（从 IAP_APP_ADDR 开始） */
    uint32_t app_version;       /* 固件版本号（由上位机指定） */
    uint32_t reserved[3];       /* 对齐到 32 字节 */
} iap_info_t;

/* ---------- 协议常量 ---------- */
#define IAP_PROTO_SOF0          0xAAU
#define IAP_PROTO_SOF1          0x55U
#define IAP_PROTO_HEADER_LEN    6U              /* SOF(2)+CMD+SEQ+LEN(2) */
#define IAP_PROTO_CRC_LEN       4U
#define IAP_PROTO_DATA_MAX      256U            /* 单个 DATA 包最大数据字节数 */
#define IAP_PROTO_MAX_PAYLOAD   (4U + IAP_PROTO_DATA_MAX)  /* offset(4)+data */

#define IAP_CMD_REPLY_FLAG      0x80U
#define IAP_PROTO_VERSION       2U      /* 2: 复位前驱动 PA12 拉低强制 USB 断开重枚举 */
#define IAP_ROLE_APP            0U
#define IAP_ROLE_BOOTLOADER     1U

typedef enum {
    IAP_CMD_PING        = 0x01,
    IAP_CMD_GET_INFO    = 0x02,
    IAP_CMD_ENTER_BOOT  = 0x03,
    IAP_CMD_BEGIN       = 0x10,
    IAP_CMD_DATA        = 0x11,
    IAP_CMD_ABORT       = 0x12,
    IAP_CMD_END         = 0x20,
    IAP_CMD_RESET       = 0x21,
} iap_cmd_t;

typedef enum {
    IAP_OK          = 0,
    IAP_ERR_CMD     = 1,       /* 未知命令 */
    IAP_ERR_PARAM   = 2,       /* 参数格式错误 */
    IAP_ERR_STATE   = 3,       /* 当前状态不允许该命令 */
    IAP_ERR_RANGE   = 4,       /* 偏移/长度越界或顺序错误 */
    IAP_ERR_FLASH   = 5,       /* 内部 Flash 擦写失败 */
    IAP_ERR_VERIFY  = 6,       /* 大小或 CRC 校验失败 */
} iap_status_t;

#endif /* __IAP_CONFIG_H */
