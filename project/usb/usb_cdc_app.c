#include "gd32f30x.h"
#include "usbd_core.h"
#include "usbd_enum.h"
#include "usbd_lld_int.h"
#include "cdc_acm_core.h"
#include "usbd_hw.h"
#include "usb_cdc_app.h"

/* 简单的字节环形缓冲区 */
typedef struct {
    uint8_t  *buf;
    uint16_t  size;             /* 必须是 2 的幂 */
    uint16_t  head;
    uint16_t  tail;
} cdc_ring;


/* 软件缓冲区的大小，两个都必须是 2 的幂 */
#define CDC_RX_RING_SIZE        512U
#define CDC_TX_RING_SIZE        1024U
/* 一次交给批量 IN 传输的字节数（库会再拆成 64 字节的包，必要时补一个
   零长度包收尾） */
#define CDC_TX_STAGE_SIZE       128U

static uint8_t cdc_rx_buffer[CDC_RX_RING_SIZE];
static uint8_t cdc_tx_buffer[CDC_TX_RING_SIZE];

static uint8_t cdc_tx_stage[CDC_TX_STAGE_SIZE];

static cdc_ring cdc_rx_ring = { cdc_rx_buffer, CDC_RX_RING_SIZE, 0U, 0U };
static cdc_ring cdc_tx_ring = { cdc_tx_buffer, CDC_TX_RING_SIZE, 0U, 0U };

/* USBD 库使用的 USB 设备实例 */
static usb_dev usb_cdc_dev;

/* 上一次的“已配置”状态，用来在重新枚举时清空缓冲区 */
static uint8_t cdc_was_configured = 0U;

/* 批量 OUT 端点已经挂起、正等着下一个包时为 1 */
static uint8_t cdc_rx_armed = 0U;

static uint16_t ring_count(const cdc_ring *r)
{
    return (uint16_t)((r->head - r->tail) & (uint16_t)(r->size - 1U));
}

static void ring_reset(cdc_ring *r)
{
    r->head = 0U;
    r->tail = 0U;
}

/* 追加 len 个字节，返回真正存进去的字节数 */
static uint16_t ring_push(cdc_ring *r, const uint8_t *data, uint16_t len)
{
    uint16_t space = (uint16_t)((r->size - 1U) - ring_count(r));
    uint16_t i;

    if (len > space) {
        len = space;
    }

    for (i = 0U; i < len; i++) {
        r->buf[r->head] = data[i];
        r->head = (uint16_t)((r->head + 1U) & (r->size - 1U));
    }

    return len;
}

/* 最多拷 len 个字节出来，但不从缓冲区里拿走 */
static uint16_t ring_peek(const cdc_ring *r, uint8_t *data, uint16_t len)
{
    uint16_t count = ring_count(r);
    uint16_t i;

    if (len > count) {
        len = count;
    }

    for (i = 0U; i < len; i++) {
        data[i] = r->buf[(uint16_t)((r->tail + i) & (r->size - 1U))];
    }

    return len;
}

/* 丢弃 len 个字节 */
static void ring_drop(cdc_ring *r, uint16_t len)
{
    r->tail = (uint16_t)((r->tail + len) & (r->size - 1U));
}

/* ------------------------------------------------------------------------- */
/* USB 类的数据                                                              */
/* ------------------------------------------------------------------------- */

static usb_cdc_handler *cdc_handler(void)
{
    if (NULL == usb_cdc_dev.class_data[CDC_COM_INTERFACE]) {
        return NULL;
    }

    return (usb_cdc_handler *)usb_cdc_dev.class_data[CDC_COM_INTERFACE];
}

/* ------------------------------------------------------------------------- */
/* 对外接口                                                                  */
/* ------------------------------------------------------------------------- */

/*!
    \brief      初始化 USB 设备并连上主机
    \param[in]  无
    \param[out] 无
    \retval     无
*/
void usb_cdc_init(void)
{
    usb_rcu_config();
    usb_gpio_config();
    usb_nvic_config();

    /* 加载 CDC ACM 描述符和类回调，初始化 USBD 内核 */
    usbd_init(&usb_cdc_dev, &cdc_desc, &cdc_class);

    /* 连上主机：主机就是看到这一步才开始枚举 */
    usbd_connect(&usb_cdc_dev);
}

/*!
    \brief      USBD 中断处理函数的内容
    \param[in]  无
    \param[out] 无
    \retval     无
*/
void usb_cdc_isr(void)
{
    usbd_isr();
}

/*!
    \brief      USB 设备的周期任务，放在主循环里调用
    \param[in]  无
    \param[out] 无
    \retval     无
*/
void usb_cdc_task(void)
{
    usb_cdc_handler *h = cdc_handler();
    uint8_t configured = usb_cdc_configured();
    uint16_t pending;
    uint16_t len;

    /* 设备重新枚举或者被拔掉时，把旧数据丢掉 */
    if (configured != cdc_was_configured) {
        cdc_was_configured = configured;
        cdc_rx_armed = 0U;
        ring_reset(&cdc_rx_ring);
        ring_reset(&cdc_tx_ring);
        return;
    }

    if ((0U == configured) || (NULL == h)) {
        /* 还没枚举成功，或者总线挂起、线被拔了 */
        return;
    }

    /* ---- 电脑 -> 板子：把收完的那个 OUT 包搬进接收环形缓冲 ---- */
    __disable_irq();

    if (1U == h->packet_receive) {
        uint32_t received = h->receive_length;

        if (received > USB_CDC_RX_LEN) {
            received = USB_CDC_RX_LEN;
        }

        /* SET_LINE_CODING 控制请求也会把这个标志置起来，要看 receive_length
           才知道是不是真的存下来了一个 OUT 包 */
        h->packet_receive = 0U;
        h->receive_length = 0U;
        cdc_rx_armed = 0U;

        if (0U != received) {
            (void)ring_push(&cdc_rx_ring, h->data, (uint16_t)received);
        }
    }

    /* 类驱动自己不会重新挂起 OUT 端点，这里让它一直等着下一个包 */
    if (0U == cdc_rx_armed) {
        cdc_acm_data_receive(&usb_cdc_dev);
        cdc_rx_armed = 1U;
    }

    __enable_irq();

    /* ---- 板子 -> 电脑：启动下一次批量 IN 传输 ---- */
    if (0U == h->packet_sent) {
        /* 上一次 IN 传输（包括末尾那个零长度包）还没结束，
           这时候 cdc_tx_stage 里的内容不能被改写 */
        return;
    }

    pending = ring_count(&cdc_tx_ring);

    if (0U != pending) {
        len = (pending > CDC_TX_STAGE_SIZE) ?
              (uint16_t)CDC_TX_STAGE_SIZE : pending;

        __disable_irq();

        (void)ring_peek(&cdc_tx_ring, cdc_tx_stage, len);
        ring_drop(&cdc_tx_ring, len);

        /* 先把端点标记成忙，等整个传输（含末尾的零长度包）发完，
           类的回调会再把它置回来 */
        h->packet_sent = 0U;

        usbd_ep_send(&usb_cdc_dev, CDC_IN_EP, cdc_tx_stage, len);

        __enable_irq();
    }
}

/*!
    \brief      查询主机是否已经配置好设备
    \param[in]  无
    \param[out] 无
    \retval     已配置返回 1，否则返回 0
*/
uint8_t usb_cdc_configured(void)
{
    return (USBD_CONFIGURED == usb_cdc_dev.cur_status) ? 1U : 0U;
}

/*!
    \brief      读走收到的数据
    \param[in]  buf: 目的缓冲区
    \param[in]  len: 最多读多少个字节
    \param[out] buf: 收到的数据
    \retval     实际拷进 buf 的字节数
*/
uint16_t usb_cdc_read(uint8_t *buf, uint16_t len)
{
    uint16_t count;

    if ((NULL == buf) || (0U == len)) {
        return 0U;
    }

    count = ring_count(&cdc_rx_ring);

    if (count > len) {
        count = len;
    }

    (void)ring_peek(&cdc_rx_ring, buf, count);
    ring_drop(&cdc_rx_ring, count);

    return count;
}

uint16_t usb_cdc_write(const uint8_t *buf, uint16_t len)
{
    uint16_t written;

    if ((NULL == buf) || (0U == len)) {
        return 0U;
    }

    if (0U == usb_cdc_configured()) {
        return 0U;
    }

    __disable_irq();
    written = ring_push(&cdc_tx_ring, buf, len);
    __enable_irq();

    return written;
}

/*!
    \brief      发送是否已经空闲
    \param[in]  无
    \param[out] 无
    \retval     1 = 发送队列为空且最后一次 IN 传输已完成；0 = 还有数据未发完
*/
uint8_t usb_cdc_tx_idle(void)
{
    usb_cdc_handler *h = cdc_handler();

    if ((0U == usb_cdc_configured()) || (NULL == h)) {
        return 1U;
    }

    return ((0U == ring_count(&cdc_tx_ring)) && (1U == h->packet_sent)) ? 1U : 0U;
}

/*!
    \brief      强制让 USB 主机检测到断开（用于复位前触发重新枚举）
    \param[in]  无
    \param[out] 无
    \retval     无

    本板 D+ 的 1.5k 上拉常接在 3.3V 上，MCU 复位时 D+ 仍为高电平，主机不会认为
    设备断开，也就不会重新枚举（OTA 在 Bootloader/App 之间跳转时会因此失联）。
    这里把 USDDP(PA12) 临时配置为推挽输出并拉低约几毫秒，主机检测到断开后再复位，
    复位后 PA12 恢复默认高阻，D+ 被上拉为高，主机会重新枚举新固件。
*/
void usb_cdc_disconnect(void)
{
    volatile uint32_t i;

    /* 状态置为未连接；如果板子实际用 GPIO 控制上拉也会被拉低 */
    usbd_disconnect(&usb_cdc_dev);

    /* 关闭 USBD 外设（CTL_SETRST | CTL_CLOSE），让 PA11/PA12 彻底释放回 GPIO；
       只关 RCU_USBD 时钟不够，USB 收发器可能还占着引脚，拉低 PA12 不会生效 */
    usbd_core_deinit(&usb_cdc_dev);

    /* 关闭 USB 中断和 USBD 时钟，接管 PA12(USBDP) */
    nvic_irq_disable((uint8_t)USBD_LP_CAN0_RX0_IRQn);
    nvic_irq_disable((uint8_t)USBD_HP_CAN0_TX_IRQn);
    nvic_irq_disable((uint8_t)USBD_WKUP_IRQn);
    rcu_periph_clock_disable(RCU_USBD);

    /* 拉低 D+，保持约几毫秒供主机检测断开（120MHz 下约 8ms） */
    rcu_periph_clock_enable(RCU_GPIOA);
    gpio_init(GPIOA, GPIO_MODE_OUT_PP, GPIO_OSPEED_2MHZ, GPIO_PIN_12);
    gpio_bit_reset(GPIOA, GPIO_PIN_12);

    for (i = 0U; i < 240000U; i++) {
        __NOP();
    }
}
