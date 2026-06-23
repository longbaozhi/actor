/**
 * @file        actor.c
 * @brief       轻量级 Actor 模型框架实现
 *
 * 平台抽象通过 actor_osal.h 提供的 os_* IPC 接口 + actor_port.h 提供的 port_* 基础接口。
 * 所有线程、消息队列、互斥锁、信号量操作均通过 OSAL 层，不再直接依赖具体 RTOS API。
 *
 * list.h 与 object 系统不依赖 Actor IPC 后端。
 * actor_osal.h 自动包含 actor_port.h + actor_err.h。
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-05-29     longboazhi   Initial version
 * 2026-06-10     longboazhi   适配 actor_osal.h IPC 抽象层
 */

#include "actor.h"
#include "actor_osal.h"     /* os_* IPC 抽象 + 自动包含 actor_port.h / actor_err.h */

#include <string.h>    /* memset, memcpy */

/* ==================== 常量 ==================== */

/* 框架默认参数映射到 actor_cfg.h 中的用户配置项 */
#define ACTOR_DEFAULT_STACK_SIZE   ACTOR_CFG_DEFAULT_STACK
#define ACTOR_DEFAULT_PRIORITY     ACTOR_CFG_DEFAULT_PRIORITY
#define ACTOR_DEFAULT_QUEUE_SIZE   ACTOR_CFG_DEFAULT_QUEUE

/* ==================== 消息块池 ==================== */
/*
 * O(1) 固定大小块池，消除消息数据复制产生的堆碎片。
 * 块大小和数量由 actor_cfg.h 配置，池满或超块大小时自动回退到堆分配。
 */

#define POOL_BLOCK_SIZE   ACTOR_CFG_POOL_BLOCK_SIZE
#define POOL_BLOCK_COUNT  ACTOR_CFG_POOL_BLOCK_COUNT

/* 编译期断言：位图宽度 + 对齐要求 */
_Static_assert(POOL_BLOCK_COUNT <= 16, "POOL_BLOCK_COUNT must be <= 16 (uint16_t bitmap)");
_Static_assert(POOL_BLOCK_SIZE % 4 == 0, "POOL_BLOCK_SIZE must be multiple of 4");

/* 池统计，受 ACTOR_CFG_POOL_STAT 控制 */
#if ACTOR_CFG_POOL_STAT
typedef struct {
    actor_atomic(uint32_t) alloc_count;       /* 总分配请求次数 */
    actor_atomic(uint32_t) free_count;        /* 总释放次数 */
    uint32_t               pool_hits;         /* 从池成功分配次数（临界区内递增） */
    actor_atomic(uint32_t) pool_exhausted;    /* 池满回退堆分配次数 */
    actor_atomic(uint32_t) oversized;         /* 超过块大小走堆分配次数 */
    uint32_t               max_used;          /* 历史最大同时使用块数（临界区内更新） */
} actor_pool_stat_t;
#else
typedef struct { uint8_t _dummy; } actor_pool_stat_t;
#endif

static struct {
    _Alignas(4) uint8_t  blocks[POOL_BLOCK_COUNT][POOL_BLOCK_SIZE];  /* 4字节对齐，安全存储 uint32_t */
    uint16_t         free_map;          /* 块占用位图: bit=0 空闲，bit=1 已分配 */
    int              inited;
#if ACTOR_CFG_POOL_STAT
    actor_pool_stat_t stat;
#endif
} g_pool;

#if ACTOR_CFG_POOL_STAT
/* 原子递增池统计计数器 */
#define POOL_STAT_INC(name)  actor_atomic_inc(&g_pool.stat.name)
#define POOL_STAT_HIT()      g_pool.stat.pool_hits++
#define POOL_STAT_MAX(n)     do { if ((n) > g_pool.stat.max_used) g_pool.stat.max_used = (n); } while(0)
#else
#define POOL_STAT_INC(name)  (void)0
#define POOL_STAT_HIT()      (void)0
#define POOL_STAT_MAX(n)     ((void)(n))
#endif

/* 并行 popcount：16 位 bitmap 中置位个数，用于统计块使用量 */
static inline uint32_t popcount16(uint16_t v)
{
    v = (v & 0x5555) + ((v >> 1) & 0x5555);
    v = (v & 0x3333) + ((v >> 2) & 0x3333);
    v = (v & 0x0F0F) + ((v >> 4) & 0x0F0F);
    return (v & 0x00FF) + ((v >> 8) & 0x00FF);
}

/* 为消息数据分配内存：优先从块池，池满/超大则回退堆分配 */
static void *actor_alloc(const char *who, size_t size)
{
    POOL_STAT_INC(alloc_count);

    if (size > POOL_BLOCK_SIZE) {
        POOL_STAT_INC(oversized);
        port_pool_warn("[POOL] %-10s alloc %4uB -> HEAP (oversized)\n",
                   who ? who : "?", (unsigned int)size);
        return port_malloc(size);
    }

    /* 块池首次使用时的幂等初始化（位图置零，静态已清零故可省略，保留保险） */
    if (!g_pool.inited) {
        port_enter_critical();
        if (!g_pool.inited) {
            g_pool.free_map = 0;
            g_pool.inited = 1;
        }
        port_exit_critical();
    }

    port_enter_critical();
    for (int i = 0; i < POOL_BLOCK_COUNT; i++) {
        if (!(g_pool.free_map & (1 << i))) {
            g_pool.free_map |= (1 << i);
            uint32_t used = popcount16(g_pool.free_map);
            POOL_STAT_MAX(used);
            POOL_STAT_HIT();
            port_exit_critical();
            return g_pool.blocks[i];
        }
    }
    port_exit_critical();

    /* 池满，回退到堆 */
    POOL_STAT_INC(pool_exhausted);
    port_pool_warn("[POOL] %-10s alloc %4uB -> HEAP (pool exhausted, used=%u/%u)\n",
               who ? who : "?", (unsigned int)size,
               popcount16(g_pool.free_map), POOL_BLOCK_COUNT);
    return port_malloc(size);
}

/* 释放消息数据：地址在池范围内归还块，否则调用 port_free */
static void actor_free(void *ptr)
{
    if (!ptr) return;
    POOL_STAT_INC(free_count);

    uint8_t *p = (uint8_t *)ptr;
    uint8_t *base = &g_pool.blocks[0][0];
    uint8_t *end  = base + sizeof(g_pool.blocks);

    if (p >= base && p < end) {
        size_t offset = (size_t)(p - base);
        if ((offset % POOL_BLOCK_SIZE) != 0) {
            port_debug("[POOL] invalid pool pointer %p\n", ptr);
            return;
        }

        int i = (int)(offset / POOL_BLOCK_SIZE);
        port_enter_critical();
        if (!(g_pool.free_map & (1 << i))) {
            port_exit_critical();
            port_debug("[POOL] double free block %d\n", i);
            return;
        }
        g_pool.free_map &= ~(1 << i);
        port_exit_critical();
    } else {
        port_free(ptr);
    }
}

/* 公开 API：打印块池当前使用统计与历史峰值（受 ACTOR_CFG_POOL_STAT 控制） */
void actor_pool_dump(void)
{
    uint32_t used = popcount16(g_pool.free_map);
    port_printf("\n========== Actor Pool Stats ==========\n");
    port_printf("  blocks   : %u x %uB = %uB\n",
               POOL_BLOCK_COUNT, POOL_BLOCK_SIZE,
               POOL_BLOCK_COUNT * POOL_BLOCK_SIZE);
    port_printf("  used     : %u / %u\n", used, POOL_BLOCK_COUNT);
    port_printf("  free     : %u\n", POOL_BLOCK_COUNT - used);
#if ACTOR_CFG_POOL_STAT
    port_printf("  max used : %u\n", g_pool.stat.max_used);
    port_printf("  alloc    : %u total, %u pool, %u heap\n",
               actor_atomic_read(&g_pool.stat.alloc_count),
               g_pool.stat.pool_hits,
               actor_atomic_read(&g_pool.stat.pool_exhausted) + actor_atomic_read(&g_pool.stat.oversized));
    port_printf("  exhausted: %u (pool full)\n", actor_atomic_read(&g_pool.stat.pool_exhausted));
    port_printf("  oversized: %u (>%uB)\n", actor_atomic_read(&g_pool.stat.oversized), POOL_BLOCK_SIZE);
    port_printf("  free     : %u calls\n", actor_atomic_read(&g_pool.stat.free_count));
#else
    port_printf("  (stats disabled, set ACTOR_CFG_POOL_STAT=1)\n");
#endif
    port_printf("====\n\n");
}

/* ==================== 前向声明 ==================== */

static void actor_thread_entry(void *param);
static void actor_drain_queue(actor_t *actor);

/* ==================== 生命周期实现 ==================== */

actor_err_t actor_create(actor_t **out_actor, const actor_config_t *config)
{
    if (!out_actor || !config) return ACTOR_ERR_PARAM;
    if (!config->name || config->name[0] == '\0') return ACTOR_ERR_PARAM;
    if (!config->handler) return ACTOR_ERR_PARAM;

    /* 分配 Actor 控制块（calloc 保证 running/stopped/msg_count 初始为 0） */
    actor_t *actor = (actor_t *)port_calloc(1, sizeof(actor_t));
    if (!actor) {
        port_debug("[ACTOR] failed to allocate '%s'\n", config->name);
        return ACTOR_ERR_NOMEM;
    }

    /* 应用配置，未指定的字段使用框架默认值 */
    actor->handler      = config->handler;
    actor->stack_size   = config->stack_size   > 0 ? config->stack_size   : ACTOR_DEFAULT_STACK_SIZE;
    actor->priority     = config->priority     > 0 ? config->priority     : ACTOR_DEFAULT_PRIORITY;
    actor->queue_size   = config->queue_size   > 0 ? config->queue_size   : ACTOR_DEFAULT_QUEUE_SIZE;
    actor->state_size   = config->state_size;
    actor->running      = 0;
    actor->msg_count    = 0;

    /* 创建消息队列，存储 actor_msg_t 值拷贝 */
    actor->msg_queue = os_mq_create(config->name,
                                    sizeof(actor_msg_t),
                                    actor->queue_size);
    if (!actor->msg_queue) {
        port_debug("[ACTOR] '%s' mq_create failed\n", config->name);
        port_free(actor);
        return ACTOR_ERR_NORES;
    }

    /* 创建互斥锁，保护 start/stop 生命周期操作 */
    actor->mutex = os_mutex_create(config->name);
    if (!actor->mutex) {
        port_debug("[ACTOR] '%s' mutex_create failed\n", config->name);
        os_mq_delete(actor->msg_queue);
        port_free(actor);
        return ACTOR_ERR_NORES;
    }

    /* 创建停止同步信号量，线程退出时 release，stop 等待它 */
    actor->stop_sem = os_sem_create(config->name, 0);
    if (!actor->stop_sem) {
        port_debug("[ACTOR] '%s' sem_create failed\n", config->name);
        os_mutex_delete(actor->mutex);
        os_mq_delete(actor->msg_queue);
        port_free(actor);
        return ACTOR_ERR_NORES;
    }

    /* 处理私有状态：外部传入则直接使用，自分配则 port_calloc */
    if (config->state) {
        if (config->state_size == 0) {
            port_debug("[ACTOR] '%s' state provided but size is 0\n", config->name);
            os_sem_delete(actor->stop_sem);
            os_mutex_delete(actor->mutex);
            os_mq_delete(actor->msg_queue);
            port_free(actor);
            return ACTOR_ERR_PARAM;
        }
        actor->private_state = config->state;
        actor->owns_state    = 0;   /* 外部生命周期，destroy 不释放 */
    } else if (config->state_size > 0) {
        actor->private_state = port_calloc(1, config->state_size);
        if (!actor->private_state) {
            port_debug("[ACTOR] '%s' state alloc failed (%u bytes)\n",
                       config->name, (uint32_t)config->state_size);
            os_sem_delete(actor->stop_sem);
            os_mutex_delete(actor->mutex);
            os_mq_delete(actor->msg_queue);
            port_free(actor);
            return ACTOR_ERR_NOMEM;
        }
        actor->owns_state = 1;       /* 框架分配，destroy 时释放 */
    } else {
        actor->private_state = NULL;
        actor->owns_state    = 0;
    }

    /* 注册到对象系统，支持按名称查找 */
    if (obj_register(&actor->parent, OBJ_TYPE_ACTOR, config->name) != 0) {
        port_debug("[ACTOR] '%s' obj_register failed\n", config->name);
        if (actor->private_state && actor->owns_state)
            port_free(actor->private_state);
        os_sem_delete(actor->stop_sem);
        os_mutex_delete(actor->mutex);
        os_mq_delete(actor->msg_queue);
        port_free(actor);
        return ACTOR_ERR_EXIST;
    }

    *out_actor = actor;
    port_debug("[ACTOR] '%s' created (mq=%u, stack=%u, prio=%u)\n",
               config->name, actor->queue_size,
               actor->stack_size, actor->priority);
    return ACTOR_OK;
}

actor_err_t actor_start(actor_t *actor)
{
    if (!actor) return ACTOR_ERR_PARAM;
    if (obj_is_closing(&actor->parent)) return ACTOR_ERR_STATE;

    os_mutex_take(actor->mutex, OSAL_WAIT_FOREVER);
    {
        if (obj_is_closing(&actor->parent)) {
            os_mutex_release(actor->mutex);
            return ACTOR_ERR_STATE;
        }
        if (actor->running) {
            os_mutex_release(actor->mutex);
            port_debug("[ACTOR] '%s' already running\n", actor->parent.name);
            return ACTOR_ERR_STATE;
        }

        while (os_sem_take(actor->stop_sem, 0) == ACTOR_OK) {
            /* 清理上一次 stop 超时后可能遗留的退出信号 */
        }
        actor->stopped = 0;
        actor->running = 1;

        /* 创建线程 */
        actor->thread = os_thread_create(actor->parent.name,
                                         actor_thread_entry,
                                         actor,
                                         actor->stack_size,
                                         actor->priority);
        if (!actor->thread) {
            actor->running = 0;
            os_mutex_release(actor->mutex);
            port_debug("[ACTOR] '%s' thread_create failed\n", actor->parent.name);
            return ACTOR_ERR_NORES;
        }

        os_thread_startup(actor->thread);
    }
    os_mutex_release(actor->mutex);

    port_debug("[ACTOR] '%s' started\n", actor->parent.name);
    return ACTOR_OK;
}

actor_err_t actor_stop(actor_t *actor)
{
    if (!actor) return ACTOR_ERR_PARAM;

    port_debug("[ACTOR] '%s' stopping...\n", actor->parent.name);

    /* 1. 设置停止标志（先 stopped 再 running），在互斥锁内操作 */
    os_mutex_take(actor->mutex, OSAL_WAIT_FOREVER);
    {
        if (!actor->running) {
            os_mutex_release(actor->mutex);
            return ACTOR_OK;
        }
        actor->stopped = 0;
        actor->running = 0;
    }
    os_mutex_release(actor->mutex);

    /* 2. 检测是否 handler 内自停止：自身线程调用时不发送唤醒消息也不阻塞等待 */
    int self_stop = (os_thread_self() == actor->thread);

    if (!self_stop) {
        /* 2a. 外部线程：发送内部消息唤醒阻塞在 mq_recv 的线程 */
        actor_msg_t dummy;
        memset(&dummy, 0, sizeof(dummy));
        dummy.flags = MSG_FLAG_INTERNAL;
        os_mq_send(actor->msg_queue, &dummy, sizeof(dummy));

        /* 2b. 等待线程退出，最长 1000ms */
        if (os_sem_take(actor->stop_sem, 1000) != ACTOR_OK) {
            port_debug("[ACTOR] '%s' stop timeout!\n", actor->parent.name);
            return ACTOR_ERR_TIMEOUT;
        }

        actor->thread = NULL;  /* 线程已退出，避免 restart 时覆盖 */
        actor_drain_queue(actor);  /* stop 后丢弃未处理旧消息，避免 restart 处理过期数据 */
    }
    /* 自身线程场景：handler 返回后 while 循环检查 running=0 自然退出，
     * 退出时会设置 stopped=1 / thread=NULL / release stop_sem */

    port_debug("[ACTOR] '%s' stopped (msgs=%u)\n",
               actor->parent.name, actor->msg_count);
    return ACTOR_OK;
}

actor_err_t actor_destroy(actor_t *actor)
{
    if (!actor) return ACTOR_ERR_PARAM;

    /* 互斥锁内确认已安全停止 */
    os_mutex_take(actor->mutex, OSAL_WAIT_FOREVER);
    {
        if (actor->running) {
            os_mutex_release(actor->mutex);
            port_debug("[ACTOR] '%s' cannot destroy while running, stop first\n",
                       actor->parent.name);
            return ACTOR_ERR_STATE;
        }

        /* self-stop 过渡窗口：handler 内调用了 actor_stop(self) 后线程尚未完成退出。
         * running=0 已设置，线程即将在 handler 返回后退出；短暂等待 stopped 标志。 */
        if (actor->thread && !actor->stopped) {
            os_mutex_release(actor->mutex);
            int wait_ms = 0;
            while (wait_ms < 500 && actor->thread && !actor->stopped) {
                port_delay_ms(10);
                wait_ms += 10;
            }
            os_mutex_take(actor->mutex, OSAL_WAIT_FOREVER);
            if (actor->thread && !actor->stopped) {
                os_mutex_release(actor->mutex);
                port_debug("[ACTOR] '%s' thread not properly stopped, cannot destroy\n",
                           actor->parent.name);
                return ACTOR_ERR_TIMEOUT;
            }
        }

        /* 标记关闭，阻止新的 actor_find/obj_find_ref 和 actor_start 进入 */
        obj_set_closing(&actor->parent, 1);
    }
    os_mutex_release(actor->mutex);

    port_debug("[ACTOR] '%s' destroying (total msgs=%u)\n",
               actor->parent.name, actor->msg_count);

    /* 1. 等待外部借用引用释放，只保留容器所有者引用 */
    int timeout = 0;
    while (obj_get_ref_count(&actor->parent) > 1 && timeout < 1000) {
        port_delay_ms(20);
        timeout += 20;
    }
    if (obj_get_ref_count(&actor->parent) > 1) {
        port_debug("[ACTOR] '%s' destroy timeout, refs still active\n",
                   actor->parent.name);
        obj_set_closing(&actor->parent, 0);
        return ACTOR_ERR_TIMEOUT;
    }

    /* 2. 注销对象并释放容器所有者引用，随后对象即可安全销毁 */
    obj_unregister(&actor->parent);
    obj_release(&actor->parent);

    /* 3. 删除线程（actor_stop 保证线程已退出） */
    if (actor->thread) {
        os_thread_delete(actor->thread);
        actor->thread = NULL;
    }

    /* 4. 清空队列残留消息并释放其数据 */
    actor_drain_queue(actor);

    /* 5. 删除消息队列 */
    if (actor->msg_queue) {
        os_mq_delete(actor->msg_queue);
        actor->msg_queue = NULL;
    }

    /* 6. 删除停止信号量 */
    if (actor->stop_sem) {
        os_sem_delete(actor->stop_sem);
        actor->stop_sem = NULL;
    }

    /* 7. 删除互斥锁 */
    if (actor->mutex) {
        os_mutex_delete(actor->mutex);
        actor->mutex = NULL;
    }

    /* 8. 释放私有状态（仅框架自分配的） */
    if (actor->private_state && actor->owns_state) {
        port_free(actor->private_state);
        actor->private_state = NULL;
    }

    /* 9. 释放 Actor 控制块（必须在最后，此后不能再引用 actor 任何字段） */
    port_free(actor);
    return ACTOR_OK;
}

/* ==================== 通信实现 ==================== */

actor_err_t actor_send_msg(actor_t *receiver, const actor_msg_t *msg, int timeout_ms)
{
    if (!receiver || !msg) return ACTOR_ERR_PARAM;
    if (timeout_ms < 0) return ACTOR_ERR_PARAM;
    if (obj_is_closing(&receiver->parent)) return ACTOR_ERR_STATE;
    if (!receiver->running) {
        port_debug("[ACTOR] '%s' not running, msg dropped\n",
                   receiver->parent.name);
        return ACTOR_ERR_STATE;
    }
    if (msg->data_size > 0 && !msg->data) return ACTOR_ERR_PARAM;

    /* 值拷贝消息结构体，跟踪框架自分配数据 */
    actor_msg_t msg_copy = *msg;
    int own_data = 0;

    /* 无 MSG_FLAG_NO_COPY 且未提供 free_data 时，框架自动复制数据 */
    if (msg->data && msg->data_size > 0 && !msg->free_data
        && !(msg->flags & MSG_FLAG_NO_COPY)) {
        void *copy = actor_alloc(receiver->parent.name, msg->data_size);
        if (!copy) {
            port_debug("[ACTOR] '%s' data copy alloc failed (%u bytes)\n",
                       receiver->parent.name, (uint32_t)msg->data_size);
            return ACTOR_ERR_NOMEM;
        }
        memcpy(copy, msg->data, msg->data_size);
        msg_copy.data       = copy;
        msg_copy.free_data  = actor_free;
        own_data            = 1;  /* 框架分配，发送失败时自行释放 */
    }

    /* 入队 */
    actor_err_t ret = os_mq_send_wait(receiver->msg_queue,
                                      &msg_copy,
                                      sizeof(msg_copy),
                                      (uint32_t)timeout_ms);
    if (ret != ACTOR_OK) {
        /* 队列满：仅释放框架自分配的数据，不触及调用方资源 */
        if (own_data && msg_copy.data) {
            actor_free(msg_copy.data);
        }
        port_debug("[ACTOR] '%s' queue full, msg dropped\n",
                   receiver->parent.name);
        return ACTOR_ERR_NORES;
    }

    return ACTOR_OK;
}

/* 简化的异步事件发送：构建 actor_msg_t 并调用 actor_send_msg */
actor_err_t actor_send_event(actor_t *receiver, uint32_t event_id,
                     const void *data, uint32_t size)
{
    if (!receiver) return ACTOR_ERR_PARAM;
    if (size > 0 && !data) return ACTOR_ERR_PARAM;  /* data 为 NULL 时 size 必须为 0 */

    actor_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_id   = event_id;
    msg.type     = MSG_TYPE_EVENT;
    msg.data     = (void *)data;
    msg.data_size = size;

    return actor_send_msg(receiver, &msg, 0);
}

/* 按名称查找 Actor 后发送事件，找不到则静默丢弃 */
actor_err_t actor_send_event_by_name(const char *name, uint32_t event_id,
                              const void *data, uint32_t size)
{
    actor_t *receiver = actor_find(name);
    if (!receiver) {
        port_debug("[ACTOR] actor '%s' not found\n", name);
        return ACTOR_ERR_NOT_FOUND;
    }
    actor_err_t ret = actor_send_event(receiver, event_id, data, size);
    actor_release(receiver);
    return ret;
}

/* ==================== 工具实现 ==================== */

/* 通过对象系统按名称查找 Actor，利用 container_of 从 obj_t 反推 actor_t */
actor_t *actor_find(const char *name)
{
    obj_t *obj = obj_find_ref(name, OBJ_TYPE_ACTOR);
    if (!obj) return NULL;
    return list_entry(obj, actor_t, parent);
}

/* 释放 actor_find 返回的引用 */
void actor_release(actor_t *actor)
{
    if (!actor) return;
    obj_release(&actor->parent);
}

/* 获取 Actor 名称，NULL 安全返回 "NULL" */
const char *actor_get_name(actor_t *actor)
{
    return actor ? actor->parent.name : "NULL";
}

/* 检查 Actor 是否处于运行状态 */
int actor_is_running(actor_t *actor)
{
    return actor ? actor->running : 0;
}

/* ==================== 内部线程入口 ==================== */

static void actor_thread_entry(void *param)
{
    actor_t *actor = (actor_t *)param;
    actor_msg_t msg;

    port_debug("[ACTOR] '%s' thread entered\n", actor->parent.name);

    while (actor->running) {
        actor_err_t ret = os_mq_recv(actor->msg_queue,
                                     &msg, sizeof(msg),
                                     ACTOR_CFG_MQ_RECV_TICK_MS);

        if (ret == ACTOR_OK) {
            /* 内部消息（如 stop 唤醒）直接跳过 */
            if (!(msg.flags & MSG_FLAG_INTERNAL)) {
                actor->handler(actor->private_state, &msg);
                actor->msg_count++;
            }

            /* 释放消息携带的数据（池块或堆块） */
            if (msg.free_data && msg.data) {
                msg.free_data(msg.data);
            }
        }
        /* 超时返回后再次检查 running 标志以响应 stop */
    }

    os_mutex_take(actor->mutex, OSAL_WAIT_FOREVER);
    actor->stopped = 1;  /* 通知 actor_stop 线程已安全退出 */
    actor->thread = NULL;
    os_mutex_release(actor->mutex);
    os_sem_release(actor->stop_sem);
    port_debug("[ACTOR] '%s' thread exiting (msgs=%u)\n",
               actor->parent.name, actor->msg_count);
}

/* 清空队列残留消息并释放其数据，供 stop/destroy 使用 */
static void actor_drain_queue(actor_t *actor)
{
    if (!actor || !actor->msg_queue) return;

    actor_msg_t msg;
    while (os_mq_recv(actor->msg_queue, &msg, sizeof(msg), 0) == ACTOR_OK) {
        if (msg.free_data && msg.data) {
            msg.free_data(msg.data);
        }
    }
}
