#ifndef __IAP_FLASH_H
#define __IAP_FLASH_H

#include <stdint.h>
#include "iap_config.h"

/* 擦除一个 2KB 页（addr 必须页对齐），成功返回 1 */
uint8_t iap_flash_erase_page(uint32_t addr);

/* 按 32 位字写入 Flash（addr、len 必须 4 字节对齐），目标页需已擦除，成功返回 1 */
uint8_t iap_flash_program_words(uint32_t addr, const uint8_t *data, uint32_t len);

/* 读取 IAP 信息页 */
void iap_info_read(iap_info_t *info);

/* 擦除并写入 IAP 信息页，读回校验成功返回 1 */
uint8_t iap_info_write(const iap_info_t *info);

/* 把信息页的 request 字段改为指定值（magic 无效时重建），成功返回 1 */
uint8_t iap_info_set_request(uint32_t request);

/* 判断信息页记录的 App 是否有效：
   magic/request 正确、向量表合法、整包 CRC32 匹配。返回 1 表示可跳转 */
uint8_t iap_app_is_valid(const iap_info_t *info);

#endif /* __IAP_FLASH_H */
