#include "iap_crc32.h"

/* 反射多项式 0xEDB88320 的半字节查表 */
static const uint32_t s_crc32_nibble[16] = {
    0x00000000U, 0x1DB71064U, 0x3B6E20C8U, 0x26D930ACU,
    0x76DC4190U, 0x6B6B51F4U, 0x4DB26158U, 0x5005713CU,
    0xEDB88320U, 0xF00F9344U, 0xD6D6A3E8U, 0xCB61B38CU,
    0x9B64C2B0U, 0x86D3D2D4U, 0xA00AE278U, 0xBDBDF21CU
};

uint32_t iap_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    while (len > 0U) {
        crc ^= (uint32_t)(*data++);
        crc = (crc >> 4) ^ s_crc32_nibble[crc & 0x0FU];
        crc = (crc >> 4) ^ s_crc32_nibble[crc & 0x0FU];
        len--;
    }
    return crc;
}

uint32_t iap_crc32_calc(const uint8_t *data, uint32_t len)
{
    return iap_crc32_update(0xFFFFFFFFU, data, len) ^ 0xFFFFFFFFU;
}
