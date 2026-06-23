/**
 * @file        object.h
 * @brief       轻量级对象管理系统
 *
 * 借鉴 RT-Thread 内核对象系统的 intrusive container 设计：
 * - 所有对象内嵌 obj_t 基类，零开销向上转型
 * - 按类型分容器管理，通过 list.h 双向链表串联
 * - 支持名称查找、类型遍历、数量统计
 *
 * 依赖：list.h、actor_cfg.h，以及 actor_port.h 提供的临界区/日志/内存接口。
 * list.h 本身无 RTOS 依赖；object.c 需要平台临界区保护对象表。
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-05-29     longboazhi   Initial version
 */

#ifndef FRAMEWORK_OBJECT_H
#define FRAMEWORK_OBJECT_H

#include "list.h"
#include "actor_cfg.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 常量 ==================== */

#define OBJ_NAME_MAX  ACTOR_CFG_NAME_MAX       /* 来自 actor_cfg.h */

/* ==================== 类型定义 ==================== */

/**
 * 对象类型枚举
 *
 * 每种需要注册到对象系统的类型在此添加一个枚举值。
 * OBJ_TYPE_MAX 表示支持的最大类型数，也是容器数组的大小。
 */
typedef enum {
    OBJ_TYPE_NONE    = 0,    /* 无效类型 */
    OBJ_TYPE_ACTOR   = 1,    /* Actor 类型 */
    OBJ_TYPE_BUS     = 2,    /* Message Bus 类型 */
    OBJ_TYPE_MAX     = ACTOR_CFG_OBJ_TYPE_MAX,    /* 来自 actor_cfg.h */
} obj_type_t;

/**
 * 对象基类 —— 嵌入到具体对象的第一字段
 *
 * @code
 * struct my_actor {
 *     obj_t parent;       // 必须是第一个字段！
 *     ...
 * };
 *
 * // 零开销向上转型
 * my_actor_t *actor = ...;
 * obj_t *obj = (obj_t *)actor;   // == &actor->parent
 * @endcode
 */
typedef struct obj_t {
    list_node_t list;                 /* 链表节点，挂入对应类型的容器 */
    obj_type_t  type;                 /* 对象类型 */
    uint32_t    ref_count;            /* 引用计数：1 = 容器持有者，>1 = 外部借用 */
    uint8_t     closing;              /* 正在关闭：禁止新的 find/ref 进入 */
    char        name[OBJ_NAME_MAX];   /* 对象名称 */
} obj_t;

/**
 * 对象容器 —— 每个类型一个实例
 */
typedef struct obj_container_t {
    obj_type_t  type;            /* 该容器存储的对象类型 */
    list_t      object_list;     /* 该类型所有对象的链表头 */
} obj_container_t;

/* ==================== 遍历回调 ==================== */

/**
 * 对象遍历回调函数类型
 *
 * @param obj   当前遍历到的对象
 * @param arg   用户自定义参数
 * @return      0=继续遍历，非0=停止遍历
 */
typedef int (*obj_foreach_cb)(obj_t *obj, void *arg);

/* ==================== API ==================== */

/**
 * 将对象注册到系统中
 *
 * 将对象插入对应类型的容器链表中。同一类型下不允许重名。
 *
 * @param obj   对象指针（必须已分配内存并设置 type 之外的字段）
 * @param type  对象类型
 * @param name  对象名称（最多 OBJ_NAME_MAX-1 字符）
 * @return      0 成功，-1 失败（重名或参数无效）
 */
int obj_register(obj_t *obj, obj_type_t type, const char *name);

/**
 * 将对象从系统中注销
 *
 * 从容器链表中移除对象。不释放内存，由调用者管理。
 *
 * @param obj  对象指针
 */
void obj_unregister(obj_t *obj);

/**
 * 按名称查找对象
 *
 * @param name  对象名称
 * @param type  对象类型（传 OBJ_TYPE_NONE 表示不限制类型，遍历所有容器）
 * @return      找到的对象指针，失败返回 NULL
 */
obj_t *obj_find(const char *name, obj_type_t type);

/**
 * 按名称查找对象并增加引用计数
 *
 * 返回的对象需要调用 obj_release() 释放引用。
 *
 * @param name  对象名称
 * @param type  对象类型（传 OBJ_TYPE_NONE 表示不限制类型，遍历所有容器）
 * @return      找到的对象指针，失败返回 NULL
 */
obj_t *obj_find_ref(const char *name, obj_type_t type);

/**
 * 释放对象引用
 *
 * @param obj  对象指针
 */
void obj_release(obj_t *obj);

/**
 * 设置对象关闭状态
 *
 * closing=1 时对象仍保留在容器中，但 obj_find/obj_find_ref 不再返回它。
 * 调用者可在销毁等待超时时恢复 closing=0，避免对象处于已注销但未释放状态。
 *
 * @param obj      对象指针
 * @param closing  0=可查找，非0=关闭中
 */
void obj_set_closing(obj_t *obj, int closing);

/**
 * 查询对象是否处于关闭状态
 *
 * @param obj  对象指针
 * @return     1=关闭中，0=可用或 NULL
 */
int obj_is_closing(obj_t *obj);

/**
 * 获取对象引用计数
 *
 * @param obj  对象指针
 * @return     当前引用计数，NULL 返回 0
 */
uint32_t obj_get_ref_count(obj_t *obj);

/**
 * 获取某类型对象的数量
 *
 * @param type  对象类型
 * @return      对象数量
 */
uint32_t obj_get_count(obj_type_t type);

/**
 * 遍历某类型的所有对象
 *
 * 遍历实现会对快照对象临时增加引用，回调在临界区外执行。
 * 回调不得销毁当前正在回调的对象；如需销毁，请先记录名称或指针，
 * 等 obj_foreach() 返回后再执行销毁流程。
 *
 * @param type      对象类型
 * @param callback  回调函数
 * @param arg       用户参数，传给 callback
 */
void obj_foreach(obj_type_t type, obj_foreach_cb callback, void *arg);

#ifdef __cplusplus
}
#endif

#endif /* FRAMEWORK_OBJECT_H */
