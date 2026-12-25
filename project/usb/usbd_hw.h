#ifndef __USBD_HW_H
#define __USBD_HW_H

#include "usbd_conf.h"

/* 配置 48 MHz 的 USB 时钟，并打开 USBD 外设时钟 */
void usb_rcu_config(void);
/* 配置 D+ 上拉引脚（仅当 CDC_USB_PULLUP_GPIO 为 1 时才有实际动作） */
void usb_gpio_config(void);
/* 打开 USB 的两条中断线并设置优先级 */
void usb_nvic_config(void);


#endif