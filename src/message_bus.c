/**
 * @file message_bus.c
 * @brief 消息总线实现
 *
 * 同步 publish，无独立 router 线程。
 * mutex 串行化 subscribe/unsubscribe；
 * publish 仅 snapshot 阶段持锁，释放后逐个发送（actor_send_event 可阻塞）。
 *
 * 通过 actor_osal.h 平台抽象层使用互斥锁 IPC 接口。
 * 日志格式与框架统一: port_debug("[MSG_BUS] action ...\n")
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-05-29     longboazhi   Initial version
 * 2026-06-10     longboazhi   适配 actor_osal.h 互斥锁 IPC 抽象
 */

#include "message_bus.h"
#include "object.h"
#include "actor_osal.h"       /* os_* IPC 抽象 + 自动包含 actor_port.h */

#include <string.h>

/* ==================== 内部常量 ==================== */

#define MUTEX_TO_MS  100

/* ==================== 前向声明 ==================== */

static event_subscription_t *find_subscription(message_bus_t *bus, uint32_t event_id);
static void                  hash_table_insert(message_bus_t *bus, event_subscription_t *sub);
static actor_err_t           add_subscriber(message_bus_t *bus, event_subscription_t *sub, actor_t *actor);
static actor_err_t           remove_subscriber(event_subscription_t *sub, actor_t *actor);

/* ==================== 默认配置 ==================== */

bus_config_t message_bus_get_default_config(void)
{
    bus_config_t cfg = { .name = NULL, .max_subscriptions = BUS_MAX_SUBSCRIPTIONS };
    return cfg;
}

/* ==================== 统计 ==================== */

actor_err_t message_bus_get_stats(message_bus_t *bus, bus_stats_t *out_stats)
{
    if (!bus || !out_stats) return ACTOR_ERR_PARAM;

    out_stats->published_count    = bus->published_count;
    out_stats->dropped_count      = bus->dropped_count;
    out_stats->error_count        = bus->error_count;
    out_stats->hash_collisions    = bus->hash_collisions;
    out_stats->subscription_count = bus->subscription_count;
    return ACTOR_OK;
}

/* ==================== 生命周期 ==================== */

actor_err_t message_bus_create(message_bus_t **out_bus, const bus_config_t *config)
{
    if (!out_bus) return ACTOR_ERR_PARAM;

    bus_config_t def = message_bus_get_default_config();
    if (!config) config = &def;

    message_bus_t *bus = (message_bus_t *)port_calloc(1, sizeof(message_bus_t));
    if (!bus) {
        port_debug("[MSG_BUS] alloc failed (size=%u)\n", (unsigned)sizeof(message_bus_t));
        return ACTOR_ERR_NOMEM;
    }

    size_t cap = config->max_subscriptions > 0 ? config->max_subscriptions : def.max_subscriptions;
    bus->subscriptions = (event_subscription_t *)port_calloc(cap, sizeof(event_subscription_t));
    if (!bus->subscriptions) {
        port_debug("[MSG_BUS] subscriptions alloc failed (count=%u)\n", (unsigned)cap);
        port_free(bus);
        return ACTOR_ERR_NOMEM;
    }
    bus->subscription_capacity = cap;

    bus->mutex = os_mutex_create("bus_mtx");
    if (!bus->mutex) {
        port_debug("[MSG_BUS] mutex_create failed\n");
        port_free(bus->subscriptions);
        port_free(bus);
        return ACTOR_ERR_NORES;
    }

    const char *name = config->name ? config->name : "message_bus";
    if (obj_register(&bus->parent, OBJ_TYPE_BUS, name) != 0) {
        port_debug("[MSG_BUS] obj_register failed\n");
        os_mutex_delete(bus->mutex);
        port_free(bus->subscriptions);
        port_free(bus);
        return ACTOR_ERR_EXIST;
    }

    port_debug("[MSG_BUS] created (subscriptions=%u, buckets=%u)\n",
               (unsigned)cap, BUS_HASH_BUCKETS);
    *out_bus = bus;
    return ACTOR_OK;
}

actor_err_t message_bus_start(message_bus_t *bus)
{
    if (!bus) return ACTOR_ERR_PARAM;
    bus->running = true;
    port_debug("[MSG_BUS] started\n");
    return ACTOR_OK;
}

actor_err_t message_bus_stop(message_bus_t *bus)
{
    if (!bus) return ACTOR_ERR_PARAM;
    bus->running = false;
    port_debug("[MSG_BUS] stopped (pub=%u, drop=%u, err=%u)\n",
               bus->published_count, bus->dropped_count, bus->error_count);
    return ACTOR_OK;
}

actor_err_t message_bus_destroy(message_bus_t *bus)
{
    if (!bus) return ACTOR_ERR_PARAM;
    if (bus->running) {
        message_bus_stop(bus);
    }

    /* 释放订阅者数组 */
    for (size_t i = 0; i < bus->subscription_count; i++) {
        if (bus->subscriptions[i].subscribers) {
            port_free(bus->subscriptions[i].subscribers);
        }
    }
    port_free(bus->subscriptions);
    bus->subscriptions = NULL;

    /* 清理哈希桶——防御性置空，防止悬垂指针 */
    for (int i = 0; i < BUS_HASH_BUCKETS; i++) {
        bus->hash_buckets[i] = NULL;
    }

    obj_unregister(&bus->parent);
    obj_release(&bus->parent);

    if (bus->mutex) {
        os_mutex_delete(bus->mutex);
    }

    port_debug("[MSG_BUS] destroyed\n");
    port_free(bus);
    return ACTOR_OK;
}

/* ==================== Subscribe ==================== */

actor_err_t message_bus_subscribe(message_bus_t *bus, uint32_t event_id, actor_t *subscriber)
{
    if (!bus || !subscriber) return ACTOR_ERR_PARAM;

    os_mutex_take(bus->mutex, MUTEX_TO_MS);

    event_subscription_t *sub = find_subscription(bus, event_id);

    if (!sub) {
        if (bus->subscription_count >= bus->subscription_capacity) {
            os_mutex_release(bus->mutex);
            port_debug("[MSG_BUS] capacity reached (%u)\n",
                       (unsigned)bus->subscription_capacity);
            return ACTOR_ERR_NORES;
        }

        sub                      = &bus->subscriptions[bus->subscription_count];
        sub->event_id            = event_id;
        sub->subscribers         = NULL;
        sub->subscriber_count    = 0;
        sub->subscriber_capacity = 0;
        sub->next                = NULL;
        bus->subscription_count++;

        hash_table_insert(bus, sub);
    }

    actor_err_t ret = add_subscriber(bus, sub, subscriber);
    os_mutex_release(bus->mutex);

    if (ret == ACTOR_OK) {
        port_debug("[MSG_BUS] subscribe: [%s] -> 0x%04X\n",
                   actor_get_name(subscriber), event_id);
    }
    return ret;
}

/* ==================== Unsubscribe ==================== */

actor_err_t message_bus_unsubscribe(message_bus_t *bus, uint32_t event_id, actor_t *subscriber)
{
    if (!bus || !subscriber) return ACTOR_ERR_PARAM;

    os_mutex_take(bus->mutex, MUTEX_TO_MS);

    event_subscription_t *sub = find_subscription(bus, event_id);
    if (!sub) {
        os_mutex_release(bus->mutex);
        return ACTOR_ERR_NOT_FOUND;
    }

    actor_err_t ret = remove_subscriber(sub, subscriber);
    os_mutex_release(bus->mutex);

    if (ret == ACTOR_OK) {
        port_debug("[MSG_BUS] unsubscribe: [%s] from 0x%04X\n",
                   actor_get_name(subscriber), event_id);
    }
    return ret;
}

/* ==================== Publish ==================== */

actor_err_t message_bus_publish(message_bus_t *bus, uint32_t event_id,
                         const void *data, uint32_t size)
{
    if (!bus) return ACTOR_ERR_PARAM;
    if (!bus->running) return ACTOR_ERR_STATE;

    os_mutex_take(bus->mutex, MUTEX_TO_MS);

    event_subscription_t *sub = find_subscription(bus, event_id);
    if (!sub || sub->subscriber_count == 0) {
        os_mutex_release(bus->mutex);
        bus->dropped_count++;
        return ACTOR_ERR_NOT_FOUND;
    }

    /*
     * Snapshot 订阅者列表后释放锁。
     *
     * 设计权衡 —— 空间换时间，优先热路径效率：
     *   publish 是热路径，频繁调用；
     *   subscribe/unsubscribe 是冷路径，新建/销毁时调用。
     *   actor_send_event 可阻塞（等队列空间），若持锁期间阻塞
     *   会卡住所有 subscribe/unsubscribe 操作。
     *   因此锁仅保护 snapshot，释放后再逐个发送。
     *
     * 安全边界：
     *   snapshot 后 subscriber actor 可能被 destroy（冷路径、受控），
     *   发送前用 actor_is_running() 兜底。应用层约定：
     *   先 bus_stop() 再 destroy subscriber，即可消除此窗口。
     */
    size_t    count = sub->subscriber_count;
    actor_t **snap  = (actor_t **)port_malloc(count * sizeof(actor_t *));
    if (!snap) {
        os_mutex_release(bus->mutex);
        bus->error_count++;
        return ACTOR_ERR_NOMEM;
    }
    memcpy(snap, sub->subscribers, count * sizeof(actor_t *));
    os_mutex_release(bus->mutex);

    uint32_t ok = 0;
    for (size_t i = 0; i < count; i++) {
        if (!snap[i] || !actor_is_running(snap[i])) continue;

        actor_err_t ret = actor_send_event(snap[i], event_id, data, size);
        if (ret == ACTOR_OK) {
            ok++;
        } else {
            bus->error_count++;
        }
    }

    port_free(snap);

    if (ok > 0) {
        bus->published_count++;
        return ACTOR_OK;
    }

    bus->dropped_count++;
    return ACTOR_ERR_NOT_FOUND;
}

/* ==================== Hash ==================== */

static inline uint32_t hash_event_id(uint32_t event_id)
{
    return ((event_id ^ (event_id >> 16)) & (BUS_HASH_BUCKETS - 1));
}

static event_subscription_t *find_subscription(message_bus_t *bus, uint32_t event_id)
{
    uint32_t              bucket = hash_event_id(event_id);
    event_subscription_t *sub    = bus->hash_buckets[bucket];

    while (sub) {
        if (sub->event_id == event_id) return sub;
        sub = sub->next;
    }
    return NULL;
}

static void hash_table_insert(message_bus_t *bus, event_subscription_t *sub)
{
    uint32_t bucket = hash_event_id(sub->event_id);

    if (bus->hash_buckets[bucket] != NULL) {
        bus->hash_collisions++;
    }

    sub->next                     = bus->hash_buckets[bucket];
    bus->hash_buckets[bucket]     = sub;
}

/* ==================== Subscriber 管理 ==================== */

static actor_err_t add_subscriber(message_bus_t *bus, event_subscription_t *sub, actor_t *actor)
{
    (void)bus;

    /* 去重 */
    for (size_t i = 0; i < sub->subscriber_count; i++) {
        if (sub->subscribers[i] == actor) return ACTOR_OK;
    }

    /* 扩容 */
    if (sub->subscriber_count >= sub->subscriber_capacity) {
        size_t new_cap = sub->subscriber_capacity == 0
                         ? BUS_SUBSCRIBER_INIT_CAP
                         : sub->subscriber_capacity * 2;
        if (new_cap > BUS_MAX_SUBSCRIBERS_PER_EVENT)
            new_cap = BUS_MAX_SUBSCRIBERS_PER_EVENT;

        /* 容量已达上限，拒绝而非溢出 */
        if (new_cap <= sub->subscriber_capacity) {
            port_debug("[MSG_BUS] subscriber capacity full (max=%u)\n",
                       BUS_MAX_SUBSCRIBERS_PER_EVENT);
            return ACTOR_ERR_NORES;
        }

        actor_t **new_arr = (actor_t **)port_realloc(sub->subscribers,
                                                      new_cap * sizeof(actor_t *));
        if (!new_arr) {
            port_debug("[MSG_BUS] subscriber realloc failed (cap=%u)\n", (unsigned)new_cap);
            return ACTOR_ERR_NOMEM;
        }
        sub->subscribers         = new_arr;
        sub->subscriber_capacity = new_cap;
    }

    sub->subscribers[sub->subscriber_count++] = actor;
    return ACTOR_OK;
}

static actor_err_t remove_subscriber(event_subscription_t *sub, actor_t *actor)
{
    for (size_t i = 0; i < sub->subscriber_count; i++) {
        if (sub->subscribers[i] == actor) {
            sub->subscriber_count--;
            sub->subscribers[i] = sub->subscribers[sub->subscriber_count];
            return ACTOR_OK;
        }
    }
    return ACTOR_ERR_NOT_FOUND;
}
