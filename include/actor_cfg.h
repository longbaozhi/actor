/**
 * @file        actor_cfg.h
 * @brief       Actor 框架用户配置
 *
 * 修改宏值调整池参数、默认值、调试开关。
 * 所有宏均已 #ifndef 保护，可通过编译器 -D 覆盖。
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-05-29     longboazhi   Initial version
 */

#ifndef FRAMEWORK_ACTOR_CFG_H
#define FRAMEWORK_ACTOR_CFG_H

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 调试与统计 ==================== */

#ifndef ACTOR_CFG_DEBUG_LOG
#define ACTOR_CFG_DEBUG_LOG   1    /* 1=生命周期日志(create/start/stop/destroy) */
#endif

#ifndef ACTOR_CFG_POOL_STAT
#define ACTOR_CFG_POOL_STAT   1    /* 1=池统计可用（actor_pool_dump 函数） */
#endif

#ifndef ACTOR_CFG_POOL_WARN
#define ACTOR_CFG_POOL_WARN   1    /* 1=池耗尽/超块大小时打印告警 */
#endif

/* ==================== 原子操作 ==================== */

#ifndef ACTOR_CFG_USE_ATOMIC
#define ACTOR_CFG_USE_ATOMIC  0    /* 1=C11 _Atomic, 0=临界区保护 回退 */
#endif

/* ==================== 消息块池 ==================== */

#ifndef ACTOR_CFG_POOL_BLOCK_SIZE
#define ACTOR_CFG_POOL_BLOCK_SIZE    64    /* 块大小，≤此值的分配走池，>此值走堆 */
#endif

#ifndef ACTOR_CFG_POOL_BLOCK_COUNT
#define ACTOR_CFG_POOL_BLOCK_COUNT   16    /* 块数量，池总大小 = SIZE x COUNT（最大 16） */
#endif

/* ==================== Actor 默认参数 ==================== */

#ifndef ACTOR_CFG_DEFAULT_STACK
#define ACTOR_CFG_DEFAULT_STACK      2048  /* 默认线程栈（字节） */
#endif

#ifndef ACTOR_CFG_DEFAULT_PRIORITY
#define ACTOR_CFG_DEFAULT_PRIORITY   10    /* 默认线程优先级 */
#endif

#ifndef ACTOR_CFG_DEFAULT_QUEUE
#define ACTOR_CFG_DEFAULT_QUEUE      8     /* 默认消息队列容量 */
#endif

#ifndef ACTOR_CFG_MQ_RECV_TICK_MS
#define ACTOR_CFG_MQ_RECV_TICK_MS    200   /* mq_recv 超时(ms)，用于定期检查 running */
#endif

/* ==================== 对象系统 ==================== */

#ifndef ACTOR_CFG_NAME_MAX
#define ACTOR_CFG_NAME_MAX           16    /* 对象名最大长度 */
#endif

#ifndef ACTOR_CFG_OBJ_TYPE_MAX
#define ACTOR_CFG_OBJ_TYPE_MAX        8    /* 最大对象类型数 */
#endif

/* ==================== Message Bus ==================== */

#ifndef BUS_HASH_BUCKETS
#define BUS_HASH_BUCKETS              8    /* hash桶数（2的幂） */
#endif

#ifndef BUS_MAX_SUBSCRIPTIONS
#define BUS_MAX_SUBSCRIPTIONS        16    /* 最大订阅事件数 */
#endif

#ifndef BUS_MAX_SUBSCRIBERS_PER_EVENT
#define BUS_MAX_SUBSCRIBERS_PER_EVENT 4    /* 每事件最大订阅者 */
#endif

#ifndef BUS_SUBSCRIBER_INIT_CAP
#define BUS_SUBSCRIBER_INIT_CAP       2    /* 订阅者数组初始容量（< MAX，为翻倍留空间） */
#endif

#ifdef __cplusplus
}
#endif

#endif
