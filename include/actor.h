/**
 * @file        actor.h
 * @brief       轻量级 Actor 模型框架
 *
 * 基于 object.h 对象管理系统的消息驱动并发模型：
 * - 每个 Actor 是独立线程，拥有私有消息队列与状态
 * - 模块间通过异步消息通信，消除全局锁
 * - 支持按名称查找 Actor（利用 object 系统）
 * - 内置 O(1) 固定块池，零堆碎片
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-05-29     longboazhi   Initial version
 */

#ifndef FRAMEWORK_ACTOR_H
#define FRAMEWORK_ACTOR_H

#include "object.h"
#include "actor_port.h"
#include "actor_err.h"
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 前向声明 ==================== */

typedef struct actor_t  actor_t;

/* ==================== 消息定义 ==================== */

/** 消息类型 */
typedef enum {
    MSG_TYPE_COMMAND  = 0,    /* 命令：需要处理 */
    MSG_TYPE_EVENT    = 1,    /* 事件：通知 */
} msg_type_t;

/* 消息标志位 */
#define MSG_FLAG_NONE      0x00   /* 无标志 */
#define MSG_FLAG_NO_COPY   0x01   /* 不复制 data：调用者保证 data 在消息处理期间持久有效 */
#define MSG_FLAG_INTERNAL  0x80   /* 框架内部消息（如 stop 唤醒），不触发 handler */

/**
 * Actor 消息结构
 *
 * 发送时 data 会被浅拷贝到队列。数据复制规则：
 * - 若 free_data 已设置，消息入队后所有权转移，handler 返回后框架调用 free_data
 * - 若 free_data == NULL 且未设 MSG_FLAG_NO_COPY，框架自动分配副本（走块池）
 * - 若 flags & MSG_FLAG_NO_COPY，不复制 data，调用者保证生命周期
 *
 * handler 返回后，框架自动调用 free_data 释放数据。
 */
typedef struct {
    uint32_t     msg_id;                       /* 消息/命令 ID */
    msg_type_t   type;                         /* 消息类型 */
    uint8_t      flags;                        /* 标志位 (MSG_FLAG_NO_COPY 等) */
    void        *data;                         /* 数据指针 */
    size_t       data_size;                    /* 数据大小 */
    void       (*free_data)(void *data);       /* 数据释放回调：NULL=调用者管理生命周期，非NULL=框架在 handler 返回后调用 */
} actor_msg_t;

/** 消息处理函数：state 为 actor_create 时传入的私有状态 */
typedef void (*actor_handler_t)(void *state, const actor_msg_t *msg);

/* ==================== Actor 结构 ==================== */

/**
 * Actor 控制块
 *
 * obj_t parent 必须是第一个字段，支持零开销向上转型：
 *   actor_t *a = ...;  obj_t *o = (obj_t *)a;  // == &a->parent
 */
struct actor_t {
    obj_t               parent;        /* [继承] 对象基类 —— 必须是第一个字段 */
    actor_handler_t     handler;       /* 消息处理函数 */
    void               *thread;        /* 平台线程句柄 */
    void               *msg_queue;     /* 平台消息队列句柄 */
    void               *mutex;         /* 平台互斥锁句柄，保护生命周期操作 */
    void               *stop_sem;      /* 平台停止同步信号量句柄 */
    void               *private_state; /* 私有状态 */
    size_t              state_size;    /* 私有状态大小 */
    uint8_t             owns_state;    /* 是否自己分配了 state (1=需要释放) */
    actor_atomic(uint8_t) running;     /* 运行标志，线程循环检查 */
    actor_atomic(uint8_t) stopped;     /* 已停止标志，用于 stop 同步 */
    uint32_t            stack_size;    /* 线程栈大小 (字节) */
    uint8_t             priority;      /* 线程优先级 */
    uint32_t            queue_size;    /* 消息队列容量 */
    uint32_t            msg_count;     /* 已处理消息计数 */
};

/** Actor 创建配置 */
typedef struct {
    const char      *name;           /* Actor 名称，必须非空，用于 object 系统注册 */
    actor_handler_t  handler;        /* 消息处理函数，必须非 NULL */
    void            *state;          /* 外部提供的私有状态，NULL 表示自分配 */
    size_t           state_size;     /* 私有状态字节数，0 表示无状态 */
    uint32_t         stack_size;     /* 线程栈字节数，0 = ACTOR_CFG_DEFAULT_STACK */
    uint8_t          priority;       /* 线程优先级，0 = ACTOR_CFG_DEFAULT_PRIORITY */
    uint32_t         queue_size;     /* 消息队列容量，0 = ACTOR_CFG_DEFAULT_QUEUE */
} actor_config_t;

/* ==================== 生命周期 API ==================== */

/**
 * 创建 Actor（分配资源，注册到 object 系统，不启动线程）
 *
 * @param out_actor  输出 Actor 指针（不可为 NULL）
 * @param config     配置（name 和 handler 为必填）
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t actor_create(actor_t **out_actor, const actor_config_t *config);

/**
 * 启动 Actor 线程
 *
 * @param actor  Actor 指针
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t actor_start(actor_t *actor);

/**
 * 停止 Actor 线程（设置停止标志并等待线程退出）
 *
 * 资源不释放，可以再次 start。
 *
 * @param actor  Actor 指针
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t actor_stop(actor_t *actor);

/**
 * 销毁 Actor（释放所有资源，从 object 系统注销）
 *
 * @note 必须先 actor_stop 再 actor_destroy
 *
 * @param actor  Actor 指针
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t actor_destroy(actor_t *actor);

/* ==================== 通信 API ==================== */

/**
 * 发送消息到 Actor
 *
 * receiver 必须是调用方自有的 Actor 指针，或 actor_find() 返回且尚未释放的引用。
 * 消息会被复制到目标队列中。如果 msg->data != NULL 且 msg->free_data == NULL，
 * 自动分配副本并设置 free_data 为框架内部释放函数。调用者可以安全释放自己的 data。
 *
 * @param receiver    接收 Actor
 * @param msg         消息
 * @param timeout_ms  队列满时等待超时 (ms)，0=不等待立即返回
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t actor_send_msg(actor_t *receiver, const actor_msg_t *msg, int timeout_ms);

/**
 * 发送事件到 Actor（简化接口，data 会被复制）
 *
 * @param receiver  接收 Actor
 * @param event_id  事件 ID
 * @param data      数据（会被复制，可为 NULL）
 * @param size      数据大小
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t actor_send_event(actor_t *receiver, uint32_t event_id, const void *data, uint32_t size);

/**
 * 按名称发送事件（先通过 object 系统查找 Actor，再发送）
 *
 * @param name      Actor 名称
 * @param event_id  事件 ID
 * @param data      数据（会被复制）
 * @param size      数据大小
 * @return ACTOR_OK 成功，其他为错误码
 */
actor_err_t actor_send_event_by_name(const char *name, uint32_t event_id, const void *data, uint32_t size);

/* ==================== 工具 API ==================== */

/**
 * 按名称查找 Actor
 *
 * 返回的 Actor 持有对象引用，使用完必须调用 actor_release()。
 *
 * @param name  Actor 名称
 * @return      Actor 指针，未找到返回 NULL
 */
actor_t *actor_find(const char *name);

/**
 * 释放 actor_find() 返回的 Actor 引用
 */
void actor_release(actor_t *actor);

/**
 * 获取 Actor 名称
 */
const char *actor_get_name(actor_t *actor);

/**
 * 检查 Actor 是否在运行
 */
int actor_is_running(actor_t *actor);

/**
 * 打印消息数据块池统计信息（调试用）
 */
void actor_pool_dump(void);

#ifdef __cplusplus
}
#endif

#endif /* FRAMEWORK_ACTOR_H */
