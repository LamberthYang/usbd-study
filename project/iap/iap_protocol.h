#ifndef __IAP_PROTOCOL_H
#define __IAP_PROTOCOL_H

#include <stdint.h>
#include "iap_config.h"

/* 收到一帧且 CRC32 校验通过后的命令回调。
   payload 指向内部接收缓冲区，仅在回调期间有效。 */
typedef void (*iap_cmd_handler_t)(uint8_t cmd, uint8_t seq,
                                  const uint8_t *payload, uint16_t len);

/* 初始化协议解析器并注册命令处理函数（同时复位解析状态） */
void iap_proto_init(iap_cmd_handler_t handler);

/* 从 USB CDC 接收缓冲区取出数据并解析命令，需在主循环/任务里周期调用 */
void iap_proto_task(void);

/* 发送一帧（cmd 需已带应答标志 0x80）；全部写入发送环形缓冲返回 1，否则 0 */
uint8_t iap_proto_send(uint8_t cmd, uint8_t seq,
                       const uint8_t *payload, uint16_t len);

#endif /* __IAP_PROTOCOL_H */
