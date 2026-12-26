#include "gd32f30x.h"
#include "systick.h"
#include <stdio.h>
#include "main.h"
#include "usb_cdc_app.h"
#include "FreeRTOS.h"
#include "task.h"

/*!
    \brief      USB CDC 收发任务
    \param[in]  pvParameters: 未使用
    \param[out] none
    \retval     none
*/
static void usb_cdc_thread(void *pvParameters)
{
    (void)pvParameters;

    for (;;) {
        usb_cdc_task();
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

/*!
    \brief      main function
    \param[in]  none
    \param[out] none
    \retval     none
*/
int main(void)
{
    /* 注意：SysTick 由 FreeRTOS 接管，不再调用 systick_config() */

    usb_cdc_init();

    if (pdPASS != xTaskCreate(usb_cdc_thread, "usb_cdc", 512U, NULL, 2U, NULL)) {
        /* 堆不够创建任务 */
        while (1) {
        }
    }

    vTaskStartScheduler();

    /* 正常不会执行到这里（只可能是调度器启动失败） */
    while (1) {
    }
}

/* ---------- FreeRTOS 钩子函数 ---------- */

/* SysTick 中断（1ms）里被 FreeRTOS 调用，继续驱动 BSP 的软件毫秒计数，
   使依赖 systick_get_ms() 的已有代码（如 W25Q64 驱动）仍能正常工作 */
void vApplicationTickHook(void)
{
    systick_tick();
}

/* 堆分配失败 */
void vApplicationMallocFailedHook(void)
{
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

/* 任务栈溢出 */
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    (void)pcTaskName;
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}
