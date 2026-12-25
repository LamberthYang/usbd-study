#ifndef __USBD_CONF_H
#define __USBD_CONF_H

#include "gd32f30x.h"

/*--------------------------------设备相关----------------------------------------*/
/*支持的配置数量*/
#define USBD_CFG_MAX_NUM            1
/*类请求处理时看到的接口数量（cdc一般是2个）*/
#define USBD_ITF_MAX_NUM            2
/*应用用到的端点：EP0 \ EP1 IN \ EP2 IN \ EPS OUT */
#define EP_COUNT                    4
/*断点缓冲区描述符表在USB包内存里的偏移*/
#define BTABLE_OFFSET               0x0000

/*---------------------------------CDC ACM类-------------------------------------*/
/*SETUP 控制端点的端点号*/
#define CDC_COM_INTERFACE           0
/*EP2 IN,中断端点，用于串口状态通知*/
#define CDC_CMD_EP                  0x82
/*EP1 IN,批量端点（数据）*/
#define CDC_IN_EP                   0x81
/*EP3 OUT,批量端点（数据）*/
#define CDC_OUT_EP                  0x03

/*CDC通知报文的头为8个字节*/
#define CDC_ACM_CMD_PACKET_SIZE     8
/*批量端点最大包64字节*/
#define CDC_ACM_DATA_PACKET_SIZE    64

/*----------------------------------USB包内存分配--------------------------------
USBD 外设独占 512 字节的包内存。缓冲区描述符表放在 BTABLE_OFFSET
   （4 个端点，每个 8 字节，共 0x20），数据缓冲区紧跟在后面：

     btable    0x000 .. 0x01F
     EP0 OUT   0x040 .. 0x07F   （64 字节）
     EP0 IN    0x080 .. 0x0BF   （64 字节）
     CMD IN    0x0C0 .. 0x0C7   （8 字节，中断端点）
     DATA OUT  0x100 .. 0x13F   （64 字节，EP3）
     DATA IN   0x140 .. 0x17F   （64 字节，EP1）
*/
#define EP0_RX_ADDR                 0x40
#define EP0_TX_ADDR                 0x80U
#define INT_TX_ADDR                 0xC0U
#define BULK_RX_ADDR                0x100U
#define BULK_TX_ADDR                0x140U

#define USB_PULLUP              GPIOF
#define USB_PULLUP_PIN          GPIO_PIN_0

#endif

