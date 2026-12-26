#include "gd32f30x.h"
#include "systick.h"
#include "w25q64.h"
#include <string.h>

/* ---------- 硬件配置（仅本驱动内部使用） ---------- */

#define W25Q64_GPIO_PORT    GPIOA
#define W25Q64_NSS_PIN      GPIO_PIN_4
#define W25Q64_SCK_PIN      GPIO_PIN_5
#define W25Q64_MISO_PIN     GPIO_PIN_6
#define W25Q64_MOSI_PIN     GPIO_PIN_7

#define W25Q64_SPI          SPI0
#define W25Q64_SPI_CLK      RCU_SPI0

/* ---------- 命令字 / 常量 ---------- */

#define W25Q64_CMD_WRITE_ENABLE    0x06U
#define W25Q64_CMD_READ_STATUS1    0x05U
#define W25Q64_CMD_READ_DATA       0x03U
#define W25Q64_CMD_PAGE_PROGRAM    0x02U
#define W25Q64_CMD_SECTOR_ERASE    0x20U
#define W25Q64_CMD_JEDEC_ID        0x9FU

#define W25Q64_DUMMY_BYTE          0xFFU

#define W25Q64_STATUS_BUSY         0x01U
#define W25Q64_STATUS_WEL          0x02U

/* ---------- 超时（毫秒，基于 SysTick） ---------- */

#define W25Q64_SPI_TIMEOUT_MS      5U      /* 单个字节收发的等待上限 */
#define W25Q64_PROGRAM_TIMEOUT_MS  20U     /* 页编程最坏 3ms，留余量 */
#define W25Q64_ERASE_TIMEOUT_MS    1000U   /* 扇区擦除最坏 400ms，留余量 */

/* 每次 task 调用的最大传输字节数，保证单次只占用几十微秒 */
#define W25Q64_READ_CHUNK          32U
#define W25Q64_WRITE_CHUNK         32U

/* ---------- 内部状态机 ---------- */

typedef enum {
    W25Q64_JOB_NONE = 0,
    W25Q64_JOB_READ,
    W25Q64_JOB_WRITE,
    W25Q64_JOB_ERASE,
} w25q64_job_t;

typedef enum {
    W25Q64_PHASE_IDLE = 0,
    W25Q64_PHASE_READ_HEAD,         /* 发 0x03 + 地址 */
    W25Q64_PHASE_READ_DATA,         /* 分块接收数据 */
    W25Q64_PHASE_WRITE_ENABLE,      /* 发 0x06 并确认 WEL */
    W25Q64_PHASE_PAGE_HEAD,         /* 发 0x02 + 地址 */
    W25Q64_PHASE_PAGE_DATA,         /* 分块发送一页数据 */
    W25Q64_PHASE_WAIT_PROGRAM,      /* 轮询 BUSY，等页编程完成 */
    W25Q64_PHASE_ERASE_CMD,         /* 发 0x20 + 地址 */
    W25Q64_PHASE_WAIT_ERASE,        /* 轮询 BUSY，等扇区擦除完成 */
} w25q64_phase_t;

typedef struct {
    uint8_t initialized;
    w25q64_job_t job;
    w25q64_phase_t phase;
    uint32_t addr;                  /* 下一页/下一条命令使用的地址 */
    uint8_t *rx_buf;
    const uint8_t *tx_buf;
    uint32_t remaining;             /* 整个任务还没收发的字节数 */
    uint32_t page_remaining;        /* 当前页还没发送的字节数 */
    uint32_t wait_start_ms;         /* 进入 WAIT 状态时的毫秒时间戳 */
    w25q64_status_t result;         /* 最近一次任务的结果 */
} w25q64_context_t;

static w25q64_context_t s_w25q;

/* ---------- GPIO / SPI 初始化 ---------- */

static void w25q64_gpio_init(void)
{
    rcu_periph_clock_enable(RCU_GPIOA);

    /* 软件片选：普通推挽输出，默认拉高（不选中） */
    gpio_init(W25Q64_GPIO_PORT, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, W25Q64_NSS_PIN);
    gpio_bit_set(W25Q64_GPIO_PORT, W25Q64_NSS_PIN);

    /* SCK / MOSI 复用推挽，MISO 输入 */
    gpio_init(W25Q64_GPIO_PORT, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ,
              W25Q64_SCK_PIN | W25Q64_MOSI_PIN);
    gpio_init(W25Q64_GPIO_PORT, GPIO_MODE_IPU, GPIO_OSPEED_50MHZ, W25Q64_MISO_PIN);
}

static void w25q64_spi_init(void)
{
    spi_parameter_struct spi_init_struct;

    rcu_periph_clock_enable(W25Q64_SPI_CLK);

    spi_struct_para_init(&spi_init_struct);          /* 先填默认值 */
    spi_init_struct.device_mode = SPI_MASTER;
    spi_init_struct.trans_mode = SPI_TRANSMODE_FULLDUPLEX;
    spi_init_struct.frame_size = SPI_FRAMESIZE_8BIT;
    spi_init_struct.nss = SPI_NSS_SOFT;
    spi_init_struct.endian = SPI_ENDIAN_MSB;
    spi_init_struct.clock_polarity_phase = SPI_CK_PL_LOW_PH_1EDGE; /* 模式 0 */
    spi_init_struct.prescale = SPI_PSC_16;             /* 120MHz/16 = 7.5MHz */

    spi_init(W25Q64_SPI, &spi_init_struct);
    spi_enable(W25Q64_SPI);
}

/* ---------- 底层 SPI 收发 ---------- */

static void w25q64_cs_low(void)
{
    gpio_bit_reset(W25Q64_GPIO_PORT, W25Q64_NSS_PIN);
}

static void w25q64_cs_high(void)
{
    gpio_bit_set(W25Q64_GPIO_PORT, W25Q64_NSS_PIN);
}

/* 等待 SPI 标志位，带毫秒级超时，避免硬件异常时死等 */
static w25q64_status_t w25q64_wait_flag(uint32_t flag)
{
    uint32_t start_ms = systick_get_ms();

    while (RESET == spi_i2s_flag_get(W25Q64_SPI, flag)) {
        if ((systick_get_ms() - start_ms) > W25Q64_SPI_TIMEOUT_MS) {
            return W25Q64_ERR_TIMEOUT;
        }
    }
    return W25Q64_OK;
}

/* 全双工交换一个字节；rx 为 NULL 表示只发送不关心返回值 */
static w25q64_status_t w25q64_xchg(uint8_t tx, uint8_t *rx)
{
    w25q64_status_t status;
    uint8_t dummy;

    status = w25q64_wait_flag(SPI_FLAG_TBE);
    if (W25Q64_OK != status) {
        return status;
    }
    spi_i2s_data_transmit(W25Q64_SPI, tx);

    status = w25q64_wait_flag(SPI_FLAG_RBNE);
    if (W25Q64_OK != status) {
        return status;
    }
    dummy = (uint8_t)spi_i2s_data_receive(W25Q64_SPI);

    if (NULL != rx) {
        *rx = dummy;
    }
    return W25Q64_OK;
}

/* 发送命令字 + 24 位地址（调用者负责 CS） */
static w25q64_status_t w25q64_send_cmd_addr(uint8_t cmd, uint32_t addr)
{
    w25q64_status_t status;

    status = w25q64_xchg(cmd, NULL);
    if (W25Q64_OK != status) {
        return status;
    }
    status = w25q64_xchg((uint8_t)(addr >> 16), NULL);
    if (W25Q64_OK != status) {
        return status;
    }
    status = w25q64_xchg((uint8_t)(addr >> 8), NULL);
    if (W25Q64_OK != status) {
        return status;
    }
    return w25q64_xchg((uint8_t)addr, NULL);
}

/* 读状态寄存器 1（完整 CS 事务） */
static w25q64_status_t w25q64_read_status(uint8_t *status)
{
    w25q64_status_t result;
    uint8_t value = 0U;

    w25q64_cs_low();
    result = w25q64_xchg(W25Q64_CMD_READ_STATUS1, NULL);
    if (W25Q64_OK == result) {
        result = w25q64_xchg(W25Q64_DUMMY_BYTE, &value);
    }
    w25q64_cs_high();

    if (W25Q64_OK == result) {
        *status = value;
    }
    return result;
}

/* 发送写使能并确认 WEL 置位 */
static w25q64_status_t w25q64_write_enable(void)
{
    w25q64_status_t status;
    uint8_t status_reg = 0U;

    w25q64_cs_low();
    status = w25q64_xchg(W25Q64_CMD_WRITE_ENABLE, NULL);
    w25q64_cs_high();
    if (W25Q64_OK != status) {
        return status;
    }

    status = w25q64_read_status(&status_reg);
    if (W25Q64_OK != status) {
        return status;
    }
    if (0U == (status_reg & W25Q64_STATUS_WEL)) {
        return W25Q64_ERR_WEL;
    }
    return W25Q64_OK;
}

/* 结束当前任务：释放 CS，记录结果 */
static void w25q64_finish(w25q64_status_t result)
{
    w25q64_cs_high();
    s_w25q.job = W25Q64_JOB_NONE;
    s_w25q.phase = W25Q64_PHASE_IDLE;
    s_w25q.result = result;
}

/* ---------- 对外接口 ---------- */

void w25q64_init(void)
{
    w25q64_gpio_init();
    w25q64_spi_init();

    memset(&s_w25q, 0, sizeof(s_w25q));
    s_w25q.initialized = 1U;
    s_w25q.result = W25Q64_OK;
}

uint8_t w25q64_is_busy(void)
{
    return (W25Q64_JOB_NONE != s_w25q.job) ? 1U : 0U;
}

w25q64_status_t w25q64_get_result(void)
{
    return s_w25q.result;
}

w25q64_status_t w25q64_read_jedec_id(uint32_t *jedec_id)
{
    w25q64_status_t status;
    uint8_t manufacturer = 0U;
    uint8_t memory_type = 0U;
    uint8_t capacity = 0U;

    if (0U == s_w25q.initialized) {
        return W25Q64_ERR_NOT_INIT;
    }
    if (W25Q64_JOB_NONE != s_w25q.job) {
        return W25Q64_ERR_BUSY;
    }
    if (NULL == jedec_id) {
        return W25Q64_ERR_PARAM;
    }

    w25q64_cs_low();
    status = w25q64_xchg(W25Q64_CMD_JEDEC_ID, NULL);
    if (W25Q64_OK == status) {
        status = w25q64_xchg(W25Q64_DUMMY_BYTE, &manufacturer);
    }
    if (W25Q64_OK == status) {
        status = w25q64_xchg(W25Q64_DUMMY_BYTE, &memory_type);
    }
    if (W25Q64_OK == status) {
        status = w25q64_xchg(W25Q64_DUMMY_BYTE, &capacity);
    }
    w25q64_cs_high();

    if (W25Q64_OK == status) {
        *jedec_id = ((uint32_t)manufacturer << 16) |
                    ((uint32_t)memory_type << 8) |
                    (uint32_t)capacity;
    }
    return status;
}

w25q64_status_t w25q64_read_start(uint32_t addr, uint8_t *buf, uint32_t len)
{
    if (0U == s_w25q.initialized) {
        return W25Q64_ERR_NOT_INIT;
    }
    if (W25Q64_JOB_NONE != s_w25q.job) {
        return W25Q64_ERR_BUSY;
    }
    if ((NULL == buf) || (0U == len) ||
        (addr >= W25Q64_FLASH_SIZE) ||
        (len > (W25Q64_FLASH_SIZE - addr))) {
        return W25Q64_ERR_PARAM;
    }

    s_w25q.job = W25Q64_JOB_READ;
    s_w25q.phase = W25Q64_PHASE_READ_HEAD;
    s_w25q.addr = addr;
    s_w25q.rx_buf = buf;
    s_w25q.remaining = len;
    s_w25q.result = W25Q64_OK;
    return W25Q64_OK;
}

w25q64_status_t w25q64_write_start(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    if (0U == s_w25q.initialized) {
        return W25Q64_ERR_NOT_INIT;
    }
    if (W25Q64_JOB_NONE != s_w25q.job) {
        return W25Q64_ERR_BUSY;
    }
    if ((NULL == buf) || (0U == len) ||
        (addr >= W25Q64_FLASH_SIZE) ||
        (len > (W25Q64_FLASH_SIZE - addr))) {
        return W25Q64_ERR_PARAM;
    }

    s_w25q.job = W25Q64_JOB_WRITE;
    s_w25q.phase = W25Q64_PHASE_WRITE_ENABLE;
    s_w25q.addr = addr;
    s_w25q.tx_buf = buf;
    s_w25q.remaining = len;
    s_w25q.result = W25Q64_OK;
    return W25Q64_OK;
}

w25q64_status_t w25q64_sector_erase_start(uint32_t addr)
{
    if (0U == s_w25q.initialized) {
        return W25Q64_ERR_NOT_INIT;
    }
    if (W25Q64_JOB_NONE != s_w25q.job) {
        return W25Q64_ERR_BUSY;
    }
    if (addr >= W25Q64_FLASH_SIZE) {
        return W25Q64_ERR_PARAM;
    }

    s_w25q.job = W25Q64_JOB_ERASE;
    s_w25q.phase = W25Q64_PHASE_WRITE_ENABLE;
    s_w25q.addr = addr & ~(W25Q64_SECTOR_SIZE - 1U);   /* 扇区起始地址对齐 */
    s_w25q.result = W25Q64_OK;
    return W25Q64_OK;
}

/* 状态机推进：每次调用只做一小段工作，然后立刻返回主循环 */
void w25q64_task(void)
{
    w25q64_status_t status;

    if (W25Q64_JOB_NONE == s_w25q.job) {
        return;
    }

    switch (s_w25q.phase) {
    case W25Q64_PHASE_READ_HEAD:
        w25q64_cs_low();
        status = w25q64_send_cmd_addr(W25Q64_CMD_READ_DATA, s_w25q.addr);
        if (W25Q64_OK != status) {
            w25q64_finish(status);
            break;
        }
        s_w25q.phase = W25Q64_PHASE_READ_DATA;
        break;

    case W25Q64_PHASE_READ_DATA: {
        uint32_t count = s_w25q.remaining;
        uint8_t byte;

        if (count > W25Q64_READ_CHUNK) {
            count = W25Q64_READ_CHUNK;
        }
        while (count > 0U) {
            status = w25q64_xchg(W25Q64_DUMMY_BYTE, &byte);
            if (W25Q64_OK != status) {
                w25q64_finish(status);
                return;
            }
            *s_w25q.rx_buf++ = byte;
            s_w25q.remaining--;
            count--;
        }
        if (0U == s_w25q.remaining) {
            w25q64_finish(W25Q64_OK);
        }
        break;
    }

    case W25Q64_PHASE_WRITE_ENABLE:
        status = w25q64_write_enable();
        if (W25Q64_OK != status) {
            w25q64_finish(status);
            break;
        }
        if (W25Q64_JOB_ERASE == s_w25q.job) {
            s_w25q.phase = W25Q64_PHASE_ERASE_CMD;
        } else {
            s_w25q.phase = W25Q64_PHASE_PAGE_HEAD;
        }
        break;

    case W25Q64_PHASE_PAGE_HEAD: {
        uint32_t page_offset = s_w25q.addr % W25Q64_PAGE_SIZE;
        uint32_t chunk = W25Q64_PAGE_SIZE - page_offset;

        if (chunk > s_w25q.remaining) {
            chunk = s_w25q.remaining;
        }

        w25q64_cs_low();
        status = w25q64_send_cmd_addr(W25Q64_CMD_PAGE_PROGRAM, s_w25q.addr);
        if (W25Q64_OK != status) {
            w25q64_finish(status);
            break;
        }

        s_w25q.page_remaining = chunk;
        s_w25q.addr += chunk;               /* 下一页的起始地址 */
        s_w25q.phase = W25Q64_PHASE_PAGE_DATA;
        break;
    }

    case W25Q64_PHASE_PAGE_DATA: {
        uint32_t count = s_w25q.page_remaining;

        if (count > W25Q64_WRITE_CHUNK) {
            count = W25Q64_WRITE_CHUNK;
        }
        while (count > 0U) {
            status = w25q64_xchg(*s_w25q.tx_buf, NULL);
            if (W25Q64_OK != status) {
                w25q64_finish(status);
                return;
            }
            s_w25q.tx_buf++;
            s_w25q.page_remaining--;
            s_w25q.remaining--;
            count--;
        }
        if (0U == s_w25q.page_remaining) {
            w25q64_cs_high();
            s_w25q.wait_start_ms = systick_get_ms();
            s_w25q.phase = W25Q64_PHASE_WAIT_PROGRAM;
        }
        break;
    }

    case W25Q64_PHASE_WAIT_PROGRAM: {
        uint8_t status_reg = 0U;

        status = w25q64_read_status(&status_reg);
        if (W25Q64_OK != status) {
            w25q64_finish(status);
            break;
        }
        if (0U != (status_reg & W25Q64_STATUS_BUSY)) {
            if ((systick_get_ms() - s_w25q.wait_start_ms) > W25Q64_PROGRAM_TIMEOUT_MS) {
                w25q64_finish(W25Q64_ERR_TIMEOUT);
            }
            break;
        }
        if (0U == s_w25q.remaining) {
            w25q64_finish(W25Q64_OK);
        } else {
            s_w25q.phase = W25Q64_PHASE_WRITE_ENABLE;   /* 继续下一页 */
        }
        break;
    }

    case W25Q64_PHASE_ERASE_CMD:
        w25q64_cs_low();
        status = w25q64_send_cmd_addr(W25Q64_CMD_SECTOR_ERASE, s_w25q.addr);
        if (W25Q64_OK != status) {
            w25q64_finish(status);
            break;
        }
        w25q64_cs_high();
        s_w25q.wait_start_ms = systick_get_ms();
        s_w25q.phase = W25Q64_PHASE_WAIT_ERASE;
        break;

    case W25Q64_PHASE_WAIT_ERASE: {
        uint8_t status_reg = 0U;

        status = w25q64_read_status(&status_reg);
        if (W25Q64_OK != status) {
            w25q64_finish(status);
            break;
        }
        if (0U != (status_reg & W25Q64_STATUS_BUSY)) {
            if ((systick_get_ms() - s_w25q.wait_start_ms) > W25Q64_ERASE_TIMEOUT_MS) {
                w25q64_finish(W25Q64_ERR_TIMEOUT);
            }
            break;
        }
        w25q64_finish(W25Q64_OK);
        break;
    }

    default:
        w25q64_finish(W25Q64_ERR_PARAM);
        break;
    }
}
