/**
 * @file        actor_port.h
 * @brief       Actor 框架平台抽象层（基础原语）
 *
 * 通过 rtconfig.h 自动检测 RT-Thread，提供 port_* 基础原语接口。
 * 线程/队列/互斥锁/信号量等 IPC 操作已独立到 actor_osal.h，本文件不依赖
 * actor.c / message_bus.c 的 IPC 后端选择。
 *
 * 抽象接口：
 *   port_printf / port_debug / port_pool_warn  日志（条件编译控制）
 *   port_enter_critical / port_exit_critical   临界区
 *   port_malloc / port_calloc / port_realloc / port_free  内存分配
 *   port_delay_ms                              延时
 *   actor_atomic / actor_atomic_inc / actor_atomic_read  原子操作
 *
 * 同时定义 ACTOR_PORT_RTTHREAD / ACTOR_PORT_FREERTOS 宏供 actor_osal.h 分流。
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-05-29     longboazhi   Initial version
 * 2026-06-10     longboazhi   IPC 分离至 actor_osal.h，新增 FreeRTOS realloc/calloc 实现
 */

#ifndef FRAMEWORK_ACTOR_PORT_H
#define FRAMEWORK_ACTOR_PORT_H

#include "actor_cfg.h"
#include <stdint.h>    /* uint32_t */
#include <string.h>    /* memset() for port_calloc */

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 平台自动检测 ==================== */

/*
 * 检测当前 RTOS 平台，定义 ACTOR_PORT_RTTHREAD / ACTOR_PORT_FREERTOS。
 * actor_osal.h 通过这两个宏分流 IPC 后端实现。
 * 检测原理：rtconfig.h 是 RT-Thread 项目的标志文件；
 *          若手动定义 ACTOR_PORT_FREERTOS 则强制走 FreeRTOS 分支。
 */
#if __has_include("rtconfig.h") && !defined(ACTOR_PORT_FREERTOS)
  #include <rtthread.h>
  #define ACTOR_PORT_RTTHREAD

  /* RT-Thread 平台 port 宏映射 */
  #define port_printf(...)              rt_kprintf(__VA_ARGS__)
  #define port_enter_critical()         rt_enter_critical()
  #define port_exit_critical()          rt_exit_critical()
  #define port_malloc(s)                rt_malloc(s)
  #define port_calloc(n, sz)            rt_calloc(n, sz)
  #define port_realloc(p, sz)           rt_realloc(p, sz)
  #define port_free(p)                  rt_free(p)
  #define port_delay_ms(ms)             rt_thread_mdelay(ms)

/* FreeRTOS 基础 port 分支：IPC 后端由 actor_osal.h 补齐 */
#elif defined(ACTOR_PORT_FREERTOS)
  #include "FreeRTOS.h"
  #include "task.h"
  #include "queue.h"
  #include "semphr.h"

  /* FreeRTOS 平台 port 宏映射 */
  #define port_printf(...)              /* user-supplied: printf, ESP_LOGI, etc. */
  #define port_enter_critical()         taskENTER_CRITICAL()
  #define port_exit_critical()          taskEXIT_CRITICAL()
  #define port_malloc(s)                pvPortMalloc(s)
  #define port_free(p)                  vPortFree(p)
  #define port_delay_ms(ms)             vTaskDelay(pdMS_TO_TICKS(ms))

  /* port_realloc: FreeRTOS 无原生 realloc，用 malloc+memcpy+free 组合 */
  static inline void * __port_realloc_impl(void *p, size_t old_sz, size_t new_sz) {
      void *new_p = pvPortMalloc(new_sz);
      if (new_p) {
          if (p) memcpy(new_p, p, old_sz < new_sz ? old_sz : new_sz);
          vPortFree(p);
      }
      return new_p;
  }
  #define port_realloc(p, sz)           __port_realloc_impl(p, 0, sz)

  /* port_calloc: FreeRTOS 无原生 calloc，手动实现 */
  static inline void * __port_calloc_impl(size_t n, size_t sz) {
      size_t total;
      if (sz != 0 && n > (size_t)-1 / sz) return NULL;  /* 溢出检查 */
      total = n * sz;
      void *p = pvPortMalloc(total);
      if (p) memset(p, 0, total);
      return p;
  }
  #define port_calloc(n, sz)            __port_calloc_impl(n, sz)

#else
  #error "actor_port.h: unsupported platform. Add port macros for your RTOS here."
#endif

/* ==================== 原子操作 ==================== */

#if ACTOR_CFG_USE_ATOMIC
  #include <stdatomic.h>

  #define actor_atomic(T)        _Atomic T
  #define actor_atomic_inc(p)    atomic_fetch_add_explicit(p, 1, memory_order_relaxed)
  #define actor_atomic_read(p)   atomic_load_explicit(p, memory_order_relaxed)

#else
  /*
   * 单核回退：临界区保护 RMW 操作，volatile 防止编译器优化掉单次读写。
   * Cortex-M4 上 uint32_t / uint8_t 的单次 load/store 本身是原子指令。
   */
  #define actor_atomic(T)        volatile T

  static inline uint32_t __actor_atomic_inc(volatile uint32_t *p) {
      port_enter_critical();
      uint32_t val = (*p)++;
      port_exit_critical();
      return val;
  }
  #define actor_atomic_inc(p)    __actor_atomic_inc(p)

  static inline uint32_t __actor_atomic_read(volatile uint32_t *p) {
      return *p;
  }
  #define actor_atomic_read(p)   __actor_atomic_read(p)
#endif

/* ==================== 条件编译日志 ==================== */

#if ACTOR_CFG_DEBUG_LOG
  #define port_debug(fmt, ...)  port_printf(fmt, ##__VA_ARGS__)
#else
  #define port_debug(...)
#endif

#if ACTOR_CFG_POOL_WARN
  #define port_pool_warn(fmt, ...)  port_printf(fmt, ##__VA_ARGS__)
#else
  #define port_pool_warn(...)
#endif

#ifdef __cplusplus
}
#endif

#endif
