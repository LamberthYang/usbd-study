#include "usbd_hw.h"

void usb_rcu_config(void)
{
    uint32_t sys_clk = rcu_clock_freq_get(CK_SYS);

    if (48000000U == sys_clk) {
        rcu_usb_clock_config(RCU_CKUSB_CKPLL_DIV1);
    } else if (72000000U == sys_clk) {
        rcu_usb_clock_config(RCU_CKUSB_CKPLL_DIV1_5);
    } else if (96000000U == sys_clk) {
        rcu_usb_clock_config(RCU_CKUSB_CKPLL_DIV2);
    } else if (120000000U == sys_clk) {
        rcu_usb_clock_config(RCU_CKUSB_CKPLL_DIV2_5);
    } else {
        /* 这个系统时钟没法跑 USB，只能什么都不做 */
    }

    /* 打开 USBD 外设时钟（挂在 APB1 上） */
    rcu_periph_clock_enable(RCU_USBD);
}

/*!
    \brief      配置 D+ 上拉引脚
    \param[in]  无
    \param[out] 无
    \retval     无
*/
void usb_gpio_config(void)
{
#if (1 == CDC_USB_PULLUP_GPIO)

#else
    /* 这块板子上 D+ 的 1.5 kΩ 上拉是常接的，这里不用管 */
#endif
}

void usb_nvic_config(void)
{
    /* FreeRTOS 要求 4 位全部作为抢占优先级，子优先级为 0 */
    nvic_priority_group_set(NVIC_PRIGROUP_PRE4_SUB0);

    /* 数值 5~15 的中断允许调用 FreeRTOS 的 ...FromISR() API，
       这里三个 USB 中断都放在该范围内，同时保持原来的相对优先级：
       高优先级线 > 低优先级线 > 唤醒线 */
    /* 低优先级线：复位、枚举、批量传输 */
    nvic_irq_enable((uint8_t)USBD_LP_CAN0_RX0_IRQn, 6U, 0U);

    /* 高优先级线：双缓冲端点的传输完成 */
    nvic_irq_enable((uint8_t)USBD_HP_CAN0_TX_IRQn, 5U, 0U);

    /* 唤醒线：USB 挂起之后的恢复信号，要离开收发器的低功耗状态就靠它 */
    nvic_irq_enable((uint8_t)USBD_WKUP_IRQn, 7U, 0U);

}

