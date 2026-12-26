#include "gd32f30x.h"
#include "iap_flash.h"
#include "iap_crc32.h"
#include <stddef.h>
#include <string.h>

uint8_t iap_flash_erase_page(uint32_t addr)
{
    fmc_state_enum state;

    if (0U != (addr & (IAP_PAGE_SIZE - 1U))) {
        return 0U;
    }

    fmc_unlock();
    /* 注意：fmc_flag_clear 一次只能清一个标志，不能把多个标志按位或后传入 */
    fmc_flag_clear(FMC_FLAG_BANK0_END);
    fmc_flag_clear(FMC_FLAG_BANK0_PGERR);
    fmc_flag_clear(FMC_FLAG_BANK0_WPERR);
    state = fmc_page_erase(addr);
    fmc_lock();

    return (FMC_READY == state) ? 1U : 0U;
}

uint8_t iap_flash_program_words(uint32_t addr, const uint8_t *data, uint32_t len)
{
    fmc_state_enum state = FMC_READY;
    uint32_t i;

    if ((NULL == data) || (0U == len) ||
        (0U != (addr & 3U)) || (0U != (len & 3U))) {
        return 0U;
    }

    fmc_unlock();
    fmc_flag_clear(FMC_FLAG_BANK0_END);
    fmc_flag_clear(FMC_FLAG_BANK0_PGERR);
    fmc_flag_clear(FMC_FLAG_BANK0_WPERR);

    for (i = 0U; i < len; i += 4U) {
        uint32_t word = (uint32_t)data[i] |
                        ((uint32_t)data[i + 1U] << 8) |
                        ((uint32_t)data[i + 2U] << 16) |
                        ((uint32_t)data[i + 3U] << 24);
        state = fmc_word_program(addr + i, word);
        if (FMC_READY != state) {
            break;
        }
    }

    fmc_lock();
    return (FMC_READY == state) ? 1U : 0U;
}

void iap_info_read(iap_info_t *info)
{
    uint32_t i;
    uint32_t *dst = (uint32_t *)info;
    const volatile uint32_t *src = (const volatile uint32_t *)IAP_INFO_ADDR;

    for (i = 0U; i < (sizeof(iap_info_t) / sizeof(uint32_t)); i++) {
        dst[i] = src[i];
    }
}

uint8_t iap_info_write(const iap_info_t *info)
{
    uint32_t i;
    const volatile uint8_t *flash = (const volatile uint8_t *)IAP_INFO_ADDR;
    const uint8_t *src = (const uint8_t *)info;

    if (NULL == info) {
        return 0U;
    }
    if (!iap_flash_erase_page(IAP_INFO_ADDR)) {
        return 0U;
    }
    if (!iap_flash_program_words(IAP_INFO_ADDR, src, (uint32_t)sizeof(iap_info_t))) {
        return 0U;
    }

    /* 回读校验 */
    for (i = 0U; i < (uint32_t)sizeof(iap_info_t); i++) {
        if (flash[i] != src[i]) {
            return 0U;
        }
    }
    return 1U;
}

uint8_t iap_info_set_request(uint32_t request)
{
    iap_info_t info;

    iap_info_read(&info);
    if (IAP_INFO_MAGIC != info.magic) {
        memset(&info, 0, sizeof(info));
        info.magic = IAP_INFO_MAGIC;
    }
    info.request = request;

    return iap_info_write(&info);
}

uint8_t iap_app_is_valid(const iap_info_t *info)
{
    uint32_t sp;
    uint32_t reset;
    uint32_t crc;

    if (NULL == info) {
        return 0U;
    }
    if ((IAP_INFO_MAGIC != info->magic) || (IAP_INFO_REQUEST_NONE != info->request)) {
        return 0U;
    }
    if ((0U == info->app_size) || (info->app_size > IAP_APP_SIZE) ||
        (0U != (info->app_size & 3U))) {
        return 0U;
    }

    /* 向量表合法性：栈顶在 SRAM 内，复位入口落在 App 区内且为 Thumb 地址 */
    sp = *(const volatile uint32_t *)IAP_APP_ADDR;
    reset = *(const volatile uint32_t *)(IAP_APP_ADDR + 4U);

    if ((sp < IAP_SRAM_BASE) || (sp > (IAP_SRAM_BASE + IAP_SRAM_SIZE))) {
        return 0U;
    }
    if (0U == (reset & 1U)) {
        return 0U;
    }
    reset &= ~1U;
    if ((reset < IAP_APP_ADDR) || (reset >= (IAP_APP_ADDR + info->app_size))) {
        return 0U;
    }

    /* 整包 CRC 校验 */
    crc = iap_crc32_calc((const uint8_t *)IAP_APP_ADDR, info->app_size);
    return (crc == info->app_crc32) ? 1U : 0U;
}
