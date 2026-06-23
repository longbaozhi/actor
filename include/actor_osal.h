/**
 * @file        actor_osal.h
 * @brief       Actor 框架 OS 抽象层
 *
 * 统一线程/消息队列/互斥锁/信号量/时间 IPC 接口，消除 actor.c / message_bus.c
 * 对具体 RTOS API 的直接依赖。
 *
 * 设计原则：
 *   1. 错误码复用 actor_err.h
 *   2. OSAL_WAIT_FOREVER 宏映射到目标 OS 的"无限等待"常量
 *   3. OS 专属创建参数（如 RT_IPC_FLAG_FIFO）隐藏在内联实现内部
 *   4. 句柄统一使用 void *，平台类型在实现内部转换
 *   5. 所有 timeout 参数以毫秒为单位
 *
 * 接入新 RTOS：在分支末尾添加 #elif / #else 分支，实现全部 os_* 内联函数。
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-06-10     longboazhi   Initial version
 */

#ifndef FRAMEWORK_ACTOR_OSAL_H
#define FRAMEWORK_ACTOR_OSAL_H

#include "actor_port.h"     /* 自动包含 <rtthread.h> 或 <FreeRTOS.h> + port 宏 */
#include "actor_err.h"      /* actor_err_t, ACTOR_OK, ACTOR_ERR_* */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 无限等待常量 ==================== */
/*
 * OSAL_WAIT_FOREVER 映射到目标 OS 的无限等待宏。
 * 所有 os_* 接收 timeout_ms 参数的函数：
 *   timeout_ms == OSAL_WAIT_FOREVER → 无限等待
 *   timeout_ms == 0                 → 不等待，立即返回
 *   其他数值                        → 等待指定毫秒数
 */
#if defined(ACTOR_PORT_RTTHREAD)
  #define OSAL_WAIT_FOREVER    RT_WAITING_FOREVER
#elif defined(ACTOR_PORT_FREERTOS)
  #define OSAL_WAIT_FOREVER    portMAX_DELAY
#else
  #define OSAL_WAIT_FOREVER    ((uint32_t)-1)
#endif

/* ================================================================== */
/*                   各平台内联实现                                    */
/*                                                                    */
/*  所有 os_* 函数通过 static inline 在头文件内直接实现，                */
/*  无需额外 .c 文件。声明与实现合一，编译期即可内联优化。                 */
/*                                                                    */
/*  接入新 RTOS 只需在 #elif / #else 分支追加实现即可。                  */
/* ================================================================== */

#if defined(ACTOR_PORT_RTTHREAD)

/* ---- 线程 ---- */

static inline void *os_thread_create(const char *name,
                                     void (*entry)(void *),
                                     void *param,
                                     uint32_t stack_size,
                                     uint8_t priority)
{
    /* timeslice 使用固定值 10 ticks（与原 actor.c 一致） */
    return (void *)rt_thread_create(name, entry, param,
                                    stack_size, priority, 10);
}

static inline actor_err_t os_thread_startup(void *thread)
{
    rt_err_t ret = rt_thread_startup((rt_thread_t)thread);
    return (ret == RT_EOK) ? ACTOR_OK : ACTOR_ERR_NORES;
}

static inline actor_err_t os_thread_delete(void *thread)
{
    rt_err_t ret = rt_thread_delete((rt_thread_t)thread);
    return (ret == RT_EOK) ? ACTOR_OK : ACTOR_ERR_NORES;
}

static inline void *os_thread_self(void)
{
    return (void *)rt_thread_self();
}

/* ---- 消息队列 ---- */

static inline void *os_mq_create(const char *name,
                                 uint32_t msg_size,
                                 uint32_t max_msgs)
{
    /* flags 固定 RT_IPC_FLAG_FIFO，不暴露到接口 */
    return (void *)rt_mq_create(name, msg_size, max_msgs, RT_IPC_FLAG_FIFO);
}

static inline actor_err_t os_mq_delete(void *mq)
{
    rt_err_t ret = rt_mq_delete((rt_mq_t)mq);
    return (ret == RT_EOK) ? ACTOR_OK : ACTOR_ERR_NORES;
}

static inline actor_err_t os_mq_send(void *mq, const void *msg, uint32_t size)
{
    rt_err_t ret = rt_mq_send((rt_mq_t)mq, msg, size);
    return (ret == RT_EOK) ? ACTOR_OK : ACTOR_ERR_NORES;
}

static inline actor_err_t os_mq_send_wait(void *mq, const void *msg,
                                          uint32_t size, uint32_t timeout_ms)
{
    rt_tick_t ticks = (timeout_ms == OSAL_WAIT_FOREVER)
                      ? RT_WAITING_FOREVER
                      : rt_tick_from_millisecond(timeout_ms);
    rt_err_t ret = rt_mq_send_wait((rt_mq_t)mq, msg, size, ticks);
    if (ret == RT_EOK)            return ACTOR_OK;
    if (ret == -RT_ETIMEOUT)      return ACTOR_ERR_TIMEOUT;
    return ACTOR_ERR_NORES;
}

static inline actor_err_t os_mq_recv(void *mq, void *msg,
                                     uint32_t size, uint32_t timeout_ms)
{
    rt_tick_t ticks = (timeout_ms == OSAL_WAIT_FOREVER)
                      ? RT_WAITING_FOREVER
                      : rt_tick_from_millisecond(timeout_ms);
    rt_err_t ret = rt_mq_recv((rt_mq_t)mq, msg, size, ticks);
    if (ret == RT_EOK)            return ACTOR_OK;
    if (ret == -RT_ETIMEOUT)      return ACTOR_ERR_TIMEOUT;
    return ACTOR_ERR_NORES;
}

/* ---- 互斥锁 ---- */

static inline void *os_mutex_create(const char *name)
{
    return (void *)rt_mutex_create(name, RT_IPC_FLAG_FIFO);
}

static inline actor_err_t os_mutex_delete(void *mutex)
{
    rt_err_t ret = rt_mutex_delete((rt_mutex_t)mutex);
    return (ret == RT_EOK) ? ACTOR_OK : ACTOR_ERR_NORES;
}

static inline actor_err_t os_mutex_take(void *mutex, uint32_t timeout_ms)
{
    rt_tick_t ticks = (timeout_ms == OSAL_WAIT_FOREVER)
                      ? RT_WAITING_FOREVER
                      : rt_tick_from_millisecond(timeout_ms);
    rt_err_t ret = rt_mutex_take((rt_mutex_t)mutex, ticks);
    if (ret == RT_EOK)            return ACTOR_OK;
    if (ret == -RT_ETIMEOUT)      return ACTOR_ERR_TIMEOUT;
    return ACTOR_ERR_NORES;
}

static inline actor_err_t os_mutex_release(void *mutex)
{
    rt_err_t ret = rt_mutex_release((rt_mutex_t)mutex);
    return (ret == RT_EOK) ? ACTOR_OK : ACTOR_ERR_NORES;
}

/* ---- 信号量 ---- */

static inline void *os_sem_create(const char *name, uint32_t initial_count)
{
    return (void *)rt_sem_create(name, initial_count, RT_IPC_FLAG_FIFO);
}

static inline actor_err_t os_sem_delete(void *sem)
{
    rt_err_t ret = rt_sem_delete((rt_sem_t)sem);
    return (ret == RT_EOK) ? ACTOR_OK : ACTOR_ERR_NORES;
}

static inline actor_err_t os_sem_take(void *sem, uint32_t timeout_ms)
{
    rt_tick_t ticks = (timeout_ms == OSAL_WAIT_FOREVER)
                      ? RT_WAITING_FOREVER
                      : rt_tick_from_millisecond(timeout_ms);
    rt_err_t ret = rt_sem_take((rt_sem_t)sem, ticks);
    if (ret == RT_EOK)            return ACTOR_OK;
    if (ret == -RT_ETIMEOUT)      return ACTOR_ERR_TIMEOUT;
    return ACTOR_ERR_NORES;
}

static inline actor_err_t os_sem_release(void *sem)
{
    rt_err_t ret = rt_sem_release((rt_sem_t)sem);
    return (ret == RT_EOK) ? ACTOR_OK : ACTOR_ERR_NORES;
}

/* ---- 时间工具 ---- */

static inline uint32_t os_tick_from_ms(uint32_t ms)
{
    return rt_tick_from_millisecond(ms);
}

/* ========================= FreeRTOS ========================= */

#elif defined(ACTOR_PORT_FREERTOS)

/* 用于内联实现的辅助头文件 */
#include <task.h>
#include <queue.h>
#include <semphr.h>

/* ---- 线程 ---- */

static inline void *os_thread_create(const char *name,
                                     void (*entry)(void *),
                                     void *param,
                                     uint32_t stack_size,
                                     uint8_t priority)
{
    TaskHandle_t task = NULL;
    /* FreeRTOS 的栈大小以 sizeof(StackType_t) 为单位，通用移植使用 word 数 */
    UBaseType_t words = stack_size / sizeof(StackType_t);
    if (words == 0) words = 1;

    BaseType_t ret = xTaskCreate(entry, name, words, param,
                                 priority, &task);
    return (ret == pdPASS) ? (void *)task : NULL;
}

static inline actor_err_t os_thread_startup(void *thread)
{
    /* FreeRTOS: xTaskCreate 后任务即就绪，无需单独 startup */
    (void)thread;
    return ACTOR_OK;
}

static inline actor_err_t os_thread_delete(void *thread)
{
    vTaskDelete((TaskHandle_t)thread);
    return ACTOR_OK;
}

static inline void *os_thread_self(void)
{
    return (void *)xTaskGetCurrentTaskHandle();
}

/* ---- 消息队列 ---- */

static inline void *os_mq_create(const char *name,
                                 uint32_t msg_size,
                                 uint32_t max_msgs)
{
    (void)name;
    return (void *)xQueueCreate(max_msgs, msg_size);
}

static inline actor_err_t os_mq_delete(void *mq)
{
    vQueueDelete((QueueHandle_t)mq);
    return ACTOR_OK;
}

static inline actor_err_t os_mq_send(void *mq, const void *msg, uint32_t size)
{
    (void)size;
    BaseType_t ret = xQueueSend((QueueHandle_t)mq, msg, 0);
    return (ret == pdTRUE) ? ACTOR_OK : ACTOR_ERR_NORES;
}

static inline actor_err_t os_mq_send_wait(void *mq, const void *msg,
                                          uint32_t size, uint32_t timeout_ms)
{
    (void)size;
    TickType_t ticks = (timeout_ms == OSAL_WAIT_FOREVER)
                       ? portMAX_DELAY
                       : pdMS_TO_TICKS(timeout_ms);
    BaseType_t ret = xQueueSend((QueueHandle_t)mq, msg, ticks);
    if (ret == pdTRUE)           return ACTOR_OK;
    if (ret == errQUEUE_FULL)    return ACTOR_ERR_TIMEOUT;
    return ACTOR_ERR_NORES;
}

static inline actor_err_t os_mq_recv(void *mq, void *msg,
                                     uint32_t size, uint32_t timeout_ms)
{
    (void)size;
    TickType_t ticks = (timeout_ms == OSAL_WAIT_FOREVER)
                       ? portMAX_DELAY
                       : pdMS_TO_TICKS(timeout_ms);
    BaseType_t ret = xQueueReceive((QueueHandle_t)mq, msg, ticks);
    if (ret == pdTRUE)           return ACTOR_OK;
    return ACTOR_ERR_TIMEOUT;
}

/* ---- 互斥锁 ---- */

static inline void *os_mutex_create(const char *name)
{
    (void)name;
    return (void *)xSemaphoreCreateMutex();
}

static inline actor_err_t os_mutex_delete(void *mutex)
{
    vSemaphoreDelete((SemaphoreHandle_t)mutex);
    return ACTOR_OK;
}

static inline actor_err_t os_mutex_take(void *mutex, uint32_t timeout_ms)
{
    TickType_t ticks = (timeout_ms == OSAL_WAIT_FOREVER)
                       ? portMAX_DELAY
                       : pdMS_TO_TICKS(timeout_ms);
    BaseType_t ret = xSemaphoreTake((SemaphoreHandle_t)mutex, ticks);
    return (ret == pdTRUE) ? ACTOR_OK : ACTOR_ERR_TIMEOUT;
}

static inline actor_err_t os_mutex_release(void *mutex)
{
    BaseType_t ret = xSemaphoreGive((SemaphoreHandle_t)mutex);
    return (ret == pdTRUE) ? ACTOR_OK : ACTOR_ERR_NORES;
}

/* ---- 信号量 ---- */

static inline void *os_sem_create(const char *name, uint32_t initial_count)
{
    (void)name;
    SemaphoreHandle_t sem = xSemaphoreCreateCounting(0xFF, initial_count);
    return (void *)sem;
}

static inline actor_err_t os_sem_delete(void *sem)
{
    vSemaphoreDelete((SemaphoreHandle_t)sem);
    return ACTOR_OK;
}

static inline actor_err_t os_sem_take(void *sem, uint32_t timeout_ms)
{
    TickType_t ticks = (timeout_ms == OSAL_WAIT_FOREVER)
                       ? portMAX_DELAY
                       : pdMS_TO_TICKS(timeout_ms);
    BaseType_t ret = xSemaphoreTake((SemaphoreHandle_t)sem, ticks);
    return (ret == pdTRUE) ? ACTOR_OK : ACTOR_ERR_TIMEOUT;
}

static inline actor_err_t os_sem_release(void *sem)
{
    BaseType_t ret = xSemaphoreGive((SemaphoreHandle_t)sem);
    return (ret == pdTRUE) ? ACTOR_OK : ACTOR_ERR_NORES;
}

/* ---- 时间工具 ---- */

static inline uint32_t os_tick_from_ms(uint32_t ms)
{
    return pdMS_TO_TICKS(ms);
}

/* ========================= 未支持平台 ========================= */

#else
  #error "actor_osal.h: unsupported platform. Add os_* inline implementations for your RTOS."
#endif

#ifdef __cplusplus
}
#endif

#endif /* FRAMEWORK_ACTOR_OSAL_H */
