/**
 * @file message_bus.h
 * @brief 基于 actor 框架的 pub-sub 消息总线
 *
 * event_id hash O(1) 查找，链表法解决冲突。
 * 同步 publish，无独立 router 线程。
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-05-29     longboazhi   Initial version
 * 2026-06-10     longboazhi   适配 actor_osal.h 互斥锁 IPC 抽象
 */

#ifndef FRAMEWORK_MESSAGE_BUS_H
#define FRAMEWORK_MESSAGE_BUS_H

#include "actor.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 结构体 ==================== */

typedef struct message_bus_t message_bus_t;

/** 事件订阅记录 */
typedef struct event_subscription_t {
    uint32_t                     event_id;
    actor_t                    **subscribers;
    size_t                       subscriber_count;
    size_t                       subscriber_capacity;
    struct event_subscription_t *next;   /* hash 冲突链表 */
} event_subscription_t;

/** 统计快照 */
typedef struct {
    uint32_t published_count;
    uint32_t dropped_count;
    uint32_t error_count;
    uint32_t hash_collisions;
    size_t   subscription_count;
} bus_stats_t;

/** 总线配置 */
typedef struct {
    const char *name;                    /* 对象名，NULL = "message_bus" */
    size_t      max_subscriptions;       /* 0 = 使用默认值 */
} bus_config_t;

/** 消息总线 */
struct message_bus_t {
    obj_t                  parent;                        /* 内嵌 object，支持命名管理 */
    event_subscription_t  *subscriptions;
    event_subscription_t  *hash_buckets[BUS_HASH_BUCKETS];
    size_t                 subscription_count;
    size_t                 subscription_capacity;
    void                  *mutex;                        /* 互斥锁句柄 */
    volatile bool          running;

    /* 统计 */
    uint32_t               published_count;
    uint32_t               dropped_count;
    uint32_t               error_count;
    uint32_t               hash_collisions;
};

/* ==================== 生命周期 ==================== */

/**
 * @brief 创建消息总线
 * @param out_bus  输出总线指针
 * @param config   配置（NULL = 默认）
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t message_bus_create(message_bus_t **out_bus, const bus_config_t *config);

/**
 * @brief 启动消息总线（标记为运行态）
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t message_bus_start(message_bus_t *bus);

/**
 * @brief 停止总线
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t message_bus_stop(message_bus_t *bus);

/**
 * @brief 销毁总线
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t message_bus_destroy(message_bus_t *bus);

/* ==================== Pub-Sub ==================== */

/**
 * @brief 订阅事件
 * @param bus       总线
 * @param event_id  事件ID
 * @param subscriber 订阅者 actor
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t message_bus_subscribe(message_bus_t *bus, uint32_t event_id, actor_t *subscriber);

/**
 * @brief 取消订阅
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t message_bus_unsubscribe(message_bus_t *bus, uint32_t event_id, actor_t *subscriber);

/**
 * @brief 发布事件到所有订阅者（同步发送）
 *
 * 锁内 snapshot subscribers，释放锁后逐个 actor_send_event。
 * 发送可阻塞（等队列空间），热路径效率优先。
 *
 * 安全约定：先 bus_stop() 再 destroy subscriber，避免 UAF。
 *
 * @param bus       总线
 * @param event_id  事件ID
 * @param data      数据（会被复制）
 * @param size      数据大小
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t message_bus_publish(message_bus_t *bus, uint32_t event_id, const void *data, uint32_t size);

/* ==================== 查询 ==================== */

/**
 * @brief 获取总线统计快照
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t message_bus_get_stats(message_bus_t *bus, bus_stats_t *out_stats);

/**
 * @brief 获取默认配置
 */
bus_config_t message_bus_get_default_config(void);

#ifdef __cplusplus
}
#endif

#endif /* FRAMEWORK_MESSAGE_BUS_H */
