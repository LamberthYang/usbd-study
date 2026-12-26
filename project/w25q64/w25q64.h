#ifndef __W25Q64_H
#define __W25Q64_H

#include <stdint.h>

/* 容量 / 擦写粒度 */
#define W25Q64_PAGE_SIZE    256U
#define W25Q64_SECTOR_SIZE  4096U
#define W25Q64_FLASH_SIZE   (8U * 1024U * 1024U)    /* 64Mbit = 8MB */

/* 驱动操作结果 */
typedef enum {
    W25Q64_OK = 0,          /* 成功 */
    W25Q64_ERR_NOT_INIT,    /* 还没有调用 w25q64_init() */
    W25Q64_ERR_BUSY,        /* 上一次异步操作尚未完成 */
    W25Q64_ERR_PARAM,       /* 参数非法：空指针 / 长度为 0 / 地址越界 */
    W25Q64_ERR_TIMEOUT,     /* SPI 等待标志或芯片 BUSY 超时 */
    W25Q64_ERR_WEL,         /* 写使能失败（状态寄存器 WEL 未置位） */
} w25q64_status_t;

/* 初始化 GPIO 和 SPI，之后才能在主循环里调用 w25q64_task() */
void w25q64_init(void);

/* 状态机推进：必须在主循环中周期调用（不阻塞，单次最多几十微秒） */
void w25q64_task(void);

/* 是否还有异步操作未完成：1 = 忙，0 = 空闲 */
uint8_t w25q64_is_busy(void);

/* 上一次（或当前）操作的结果，忙结束后有效 */
w25q64_status_t w25q64_get_result(void);

/* 读 JEDEC ID（同步短事务，约 4 字节时间；要求驱动空闲）。
   W25Q64 正常应返回 0xEF4017（Winbond） */
w25q64_status_t w25q64_read_jedec_id(uint32_t *jedec_id);

/* 异步读：buf 由调用者提供，在操作完成前必须保持有效 */
w25q64_status_t w25q64_read_start(uint32_t addr, uint8_t *buf, uint32_t len);

/* 异步写：内部自动按 256 字节页边界拆分；目标区域需先擦除。
   buf 在操作完成前必须保持有效 */
w25q64_status_t w25q64_write_start(uint32_t addr, const uint8_t *buf, uint32_t len);

/* 异步擦除：擦除 addr 所在的一个 4KB 扇区（地址自动向下对齐） */
w25q64_status_t w25q64_sector_erase_start(uint32_t addr);

#endif
