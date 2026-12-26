/*!
    \file    usb_cdc_app.h
    \brief   USB CDC ACM 虚拟串口，应用层接口

    设备枚举成一个 USB CDC ACM 设备（也就是“虚拟串口”）。主机发来的数据存进
    一个环形缓冲区；应用要发的数据放进第二个环形缓冲区，再由固件按 64 字节的
    批量包发往主机。

    典型用法（App 中运行在 FreeRTOS 任务里）：

        usb_cdc_init();                 // 初始化一次
        for (;;) {
            usb_cdc_task();             // 必须周期调用
            n = usb_cdc_read(buf, sizeof(buf));
            if (n > 0U) {
                usb_cdc_write(buf, n);  // 原样回送
            }
            vTaskDelay(pdMS_TO_TICKS(1));
        }
*/

#ifndef __USB_CDC_APP_H
#define __USB_CDC_APP_H

#include <stdint.h>

/* 初始化时钟、中断、USBD 内核和 CDC 类，最后连上主机 */
void usb_cdc_init(void);

/* 周期任务：收走已完成的包，并把排队的数据推给主机 */
void usb_cdc_task(void);

/* USBD 中断处理函数的内容，由两个 USBD 中断向量调用 */
void usb_cdc_isr(void);

/* 主机已经枚举并配置好设备时返回 1，否则返回 0 */
uint8_t usb_cdc_configured(void);

/* 最多读 len 个字节到 buf，返回实际读到的字节数 */
uint16_t usb_cdc_read(uint8_t *buf, uint16_t len);

/* 最多把 len 个字节排进发送队列，返回真正排进去的字节数 */
uint16_t usb_cdc_write(const uint8_t *buf, uint16_t len);

/* 发送是否已经空闲：发送环形缓冲为空且最后一次 IN 传输（含末尾零长度包）
   已经完成。用于复位/跳转前确认最后一个应答真的发给了主机。 */
uint8_t usb_cdc_tx_idle(void);

/* 强制让 USB 主机检测到断开：关闭 USB 中断/时钟并把 D+(PA12) 拉低保持几毫秒。
   本板 D+ 1.5k 上拉常接，MCU 软复位时主机不会看到断开；在 NVIC_SystemReset()
   之前调用一次，复位释放 D+ 后主机就会重新枚举新固件。调用后必须复位。 */
void usb_cdc_disconnect(void);

#endif /* __USB_CDC_APP_H */