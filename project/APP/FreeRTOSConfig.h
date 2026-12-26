/*!
    \file    FreeRTOSConfig.h
    \brief   FreeRTOS 配置（GD32F303RE，Cortex-M4F，ARM Compiler 6 / GCC port）

    说明：
      - 时钟：SystemCoreClock = 120MHz，SysTick 1ms 一个 tick；
      - FreeRTOS 接管 SVC / PendSV / SysTick 三个异常（见文件末尾的宏映射），
        因此 gd32f30x_it.c 中同名的三个函数已经删除；
      - 不再调用 BSP 的 systick_config()；原 BSP 的 1ms 时基
        systick_get_ms()/delay_1ms() 由 vApplicationTickHook() 里的
        systick_tick() 继续驱动（见 main.c）；
      - 中断优先级：NVIC 使用 4 位抢占优先级（PRIGROUP_PRE4_SUB0）。
        优先级数值 0~4 的中断不能调用 FreeRTOS 的 ...FromISR() API；
        数值 5~15 的中断可以。USB 三个中断已在 usb 的 NVIC 配置中改成
        5/6/7，处于可调用 FromISR API 的范围内。
*/

#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include "gd32f30x.h"

/* ---------------- 调度器 ---------------- */
#define configUSE_PREEMPTION                        1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION     1
#define configUSE_TICKLESS_IDLE                     0
#define configCPU_CLOCK_HZ                          ( SystemCoreClock )
#define configTICK_RATE_HZ                          ( ( TickType_t ) 1000 )
#define configMAX_PRIORITIES                        ( 7 )
#define configMINIMAL_STACK_SIZE                    ( ( unsigned short ) 128 )
#define configMAX_TASK_NAME_LEN                     ( 16 )
#define configUSE_16_BIT_TICKS                      0
#define configIDLE_SHOULD_YIELD                     1
#define configUSE_TIME_SLICING                      1
#define configUSE_TASK_NOTIFICATIONS                1
#define configUSE_MUTEXES                           1
#define configUSE_RECURSIVE_MUTEXES                 1
#define configUSE_COUNTING_SEMAPHORES               1
#define configQUEUE_REGISTRY_SIZE                   8
#define configUSE_QUEUE_SETS                        0
#define configUSE_NEWLIB_REENTRANT                  0

/* ---------------- 内存 ---------------- */
#define configSUPPORT_STATIC_ALLOCATION             0
#define configSUPPORT_DYNAMIC_ALLOCATION            1
#define configTOTAL_HEAP_SIZE                       ( ( size_t ) ( 16 * 1024 ) )

/* ---------------- 钩子函数 ---------------- */
#define configUSE_IDLE_HOOK                         0
#define configUSE_TICK_HOOK                         1
#define configCHECK_FOR_STACK_OVERFLOW              2
#define configUSE_MALLOC_FAILED_HOOK                1

/* ---------------- 软件定时器 ---------------- */
#define configUSE_TIMERS                            1
#define configTIMER_TASK_PRIORITY                   ( configMAX_PRIORITIES - 1 )
#define configTIMER_QUEUE_LENGTH                    10
#define configTIMER_TASK_STACK_DEPTH                ( configMINIMAL_STACK_SIZE * 2 )

/* ---------------- Cortex-M 中断优先级 ---------------- */
#ifdef __NVIC_PRIO_BITS
    #define configPRIO_BITS                         __NVIC_PRIO_BITS
#else
    #define configPRIO_BITS                         4
#endif

#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY         15
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY    5

#define configKERNEL_INTERRUPT_PRIORITY \
    ( configLIBRARY_LOWEST_INTERRUPT_PRIORITY << ( 8U - configPRIO_BITS ) )
#define configMAX_SYSCALL_INTERRUPT_PRIORITY \
    ( configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY << ( 8U - configPRIO_BITS ) )

/* ---------------- 可选 API ---------------- */
#define INCLUDE_vTaskPrioritySet                    1
#define INCLUDE_uxTaskPriorityGet                   1
#define INCLUDE_vTaskDelete                         1
#define INCLUDE_vTaskSuspend                        1
#define INCLUDE_vTaskDelayUntil                     1
#define INCLUDE_vTaskDelay                          1
#define INCLUDE_xTaskGetSchedulerState              1
#define INCLUDE_xTaskGetCurrentTaskHandle           1
#define INCLUDE_xTaskGetIdleTaskHandle              1
#define INCLUDE_uxTaskGetStackHighWaterMark         1
#define INCLUDE_eTaskGetState                       1
#define INCLUDE_xTaskAbortDelay                     1
#define INCLUDE_xTaskGetHandle                      1
#define INCLUDE_xTaskResumeFromISR                  1
#define INCLUDE_xQueueGetMutexHolder                1
#define INCLUDE_xSemaphoreGetMutexHolder            1
#define INCLUDE_xTimerPendFunctionCall              1

/* ---------------- 异常处理函数映射到 FreeRTOS port ---------------- */
#define vPortSVCHandler                             SVC_Handler
#define xPortPendSVHandler                          PendSV_Handler
#define xPortSysTickHandler                         SysTick_Handler

/* ---------------- 断言 ---------------- */
#define configASSERT( x ) \
    if( ( x ) == 0 ) { portDISABLE_INTERRUPTS(); for( ;; ); }

#endif /* FREERTOS_CONFIG_H */
