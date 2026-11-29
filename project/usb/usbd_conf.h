#ifndef __USBD_CONF_H
#define __USBD_CONF_H

/*--------------------------------设备相关----------------------------------------*/
/*支持的配置数量*/
#define USBD_CFG_MAX_NUM    1
/*类请求处理时看到的接口数量（cdc一般是2个）*/
#define USBD_ITF_MAX_NUM    2
/*应用用到的端点：EP0 \ EP1 IN \ EP2 IN \ EPS OUT */
#define EP_COUNT            4
/*断点缓冲区描述符表在USB包内存里的偏移*/
#define BTABLE_OFFSET       0x0000

/*---------------------------------CDC ACM类-------------------------------------*/
/*SETUP 控制端点的端点号*/
#define CDC_COM_INTERFACE   0
/*EP2 IN,中断端点，用于串口状态通知*/
#define CDC_CMD_EP          0x82
/*EP1 IN,批量端点（数据）*/
#define CDC_IN_EP           0x81
/*EP3 OUT,批量端点（数据）*/
#define CDC_OUT_EP          0x03



#endif

