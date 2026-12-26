#ifndef __IAP_CRC32_H
#define __IAP_CRC32_H

#include <stdint.h>

/* 增量计算 CRC32（IEEE 802.3，同 zlib.crc32）。
   首次调用传 crc = 0xFFFFFFFF，多次累计后最后取 ~crc。 */
uint32_t iap_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len);

/* 一次性计算 buf 的 CRC32 */
uint32_t iap_crc32_calc(const uint8_t *data, uint32_t len);

#endif /* __IAP_CRC32_H */
