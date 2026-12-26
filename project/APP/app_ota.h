#ifndef __APP_OTA_H
#define __APP_OTA_H

/* 初始化 App 侧 OTA 协议处理（在调度器启动前调用一次） */
void app_ota_init(void);

/* App 侧 OTA 周期任务：解析主机命令；收到进入 Bootloader 命令后
   等待应答发送完成再软复位 */
void app_ota_task(void);

#endif /* __APP_OTA_H */
