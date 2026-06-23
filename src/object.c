/**
 * @file        object.c
 * @brief       轻量级对象管理系统实现
 *
 * 基于 list.h 双向链表库，提供对象注册/注销/名称查找/遍历功能。
 * 通过 actor_port.h 抽象平台接口（临界区、日志），list.h 零平台依赖。
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-05-29     longboazhi   Initial version
 */

#include "object.h"
#include "actor_port.h"   /* port_enter/exit_critical + port_debug */
#include <string.h>     /* strncpy, strncmp */

/* ==================== 内部变量 ==================== */

static obj_container_t g_obj_container[OBJ_TYPE_MAX];

/* ==================== 内部函数 ==================== */

/* 幂等初始化容器数组，双检锁（DCL）保证多线程安全 */
static void ensure_container_init(void)
{
    static actor_atomic(int) inited = 0;
    if (inited) return;

    port_enter_critical();
    if (inited) { port_exit_critical(); return; }

    for (int i = 0; i < OBJ_TYPE_MAX; i++) {
        g_obj_container[i].type = (obj_type_t)i;
        list_init(&g_obj_container[i].object_list);
    }
    inited = 1;
    port_exit_critical();
}

/**
 * 获取指定类型的容器
 */
static obj_container_t *get_container(obj_type_t type)
{
    if (type >= OBJ_TYPE_MAX) return NULL;
    return &g_obj_container[type];
}

/* ==================== API 实现 ==================== */

/* 注册对象到指定类型容器，首先校验参数和重名，然后填入字段并插入链表 */
int obj_register(obj_t *obj, obj_type_t type, const char *name)
{
    if (!obj || !name || name[0] == '\0') return -1;
    if (type == OBJ_TYPE_NONE || type >= OBJ_TYPE_MAX) return -1;

    /* 先行截断名称，避免长名称重名检查与存储不一致 */
    char safe_name[OBJ_NAME_MAX];
    strncpy(safe_name, name, OBJ_NAME_MAX - 1);
    safe_name[OBJ_NAME_MAX - 1] = '\0';

    ensure_container_init();

    obj_container_t *container = get_container(type);
    if (!container) return -1;

    /* 同一临界区内：检查重名 + 填写字段 + 插入链表，原子化完整注册 */
    port_enter_critical();
    {
        list_node_t *pos;
        list_for_each(pos, &container->object_list) {
            obj_t *exist = list_entry(pos, obj_t, list);
            if (strncmp(exist->name, safe_name, OBJ_NAME_MAX) == 0) {
                port_exit_critical();
                port_debug("[OBJ] name '%s' already exists in type %d\n", safe_name, type);
                return -1;
            }
        }
        obj->type = type;
        obj->ref_count = 1;
        obj->closing = 0;
        memcpy(obj->name, safe_name, OBJ_NAME_MAX);
        list_push_back(&container->object_list, &obj->list);
    }
    port_exit_critical();

    port_debug("[OBJ] registered '%s' (type=%d)\n", obj->name, type);
    return 0;
}

/* 从容器链表移除对象并清除其类型，重复注销无操作 */
void obj_unregister(obj_t *obj)
{
    if (!obj) return;

    port_enter_critical();
    if (obj->type == OBJ_TYPE_NONE) {
        port_exit_critical();
        return;  /* 已注销 */
    }
    list_remove(&obj->list);
    list_init(&obj->list);
    obj->closing = 1;
    obj->type = OBJ_TYPE_NONE;
    port_exit_critical();

    port_debug("[OBJ] unregistered '%s'\n", obj->name);
}

/* 按名称在指定类型容器中查找，OBJ_TYPE_NONE 表示遍历所有类型 */
obj_t *obj_find(const char *name, obj_type_t type)
{
    if (!name || name[0] == '\0') return NULL;

    ensure_container_init();

    /* 确定搜索范围 */
    int start, end;
    if (type == OBJ_TYPE_NONE) {
        start = 0;
        end   = OBJ_TYPE_MAX;
    } else if (type < OBJ_TYPE_MAX) {
        start = type;
        end   = type + 1;
    } else {
        return NULL;
    }

    port_enter_critical();
    for (int i = start; i < end; i++) {
        /* 跳过 NONE 类型槽 */
        if (i == OBJ_TYPE_NONE) continue;

        obj_container_t *container = &g_obj_container[i];
        list_node_t *pos;
        list_for_each(pos, &container->object_list) {
            obj_t *obj = list_entry(pos, obj_t, list);
            if (!obj->closing && strncmp(obj->name, name, OBJ_NAME_MAX) == 0) {
                port_exit_critical();
                return obj;
            }
        }
    }
    port_exit_critical();
    return NULL;
}

/* 按名称查找对象并增加引用计数，返回值需调用 obj_release() 释放 */
obj_t *obj_find_ref(const char *name, obj_type_t type)
{
    if (!name || name[0] == '\0') return NULL;

    ensure_container_init();

    int start, end;
    if (type == OBJ_TYPE_NONE) {
        start = 0;
        end   = OBJ_TYPE_MAX;
    } else if (type < OBJ_TYPE_MAX) {
        start = type;
        end   = type + 1;
    } else {
        return NULL;
    }

    port_enter_critical();
    for (int i = start; i < end; i++) {
        if (i == OBJ_TYPE_NONE) continue;

        obj_container_t *container = &g_obj_container[i];
        list_node_t *pos;
        list_for_each(pos, &container->object_list) {
            obj_t *obj = list_entry(pos, obj_t, list);
            if (!obj->closing && strncmp(obj->name, name, OBJ_NAME_MAX) == 0) {
                obj->ref_count++;
                port_exit_critical();
                return obj;
            }
        }
    }
    port_exit_critical();
    return NULL;
}

/* 释放对象引用 */
void obj_release(obj_t *obj)
{
    if (!obj) return;

    port_enter_critical();
    if (obj->ref_count > 0) {
        obj->ref_count--;
    }
    port_exit_critical();
}

/* 设置对象关闭状态；关闭中对象不会再被 find/find_ref 返回 */
void obj_set_closing(obj_t *obj, int closing)
{
    if (!obj) return;

    port_enter_critical();
    if (obj->type != OBJ_TYPE_NONE) {
        obj->closing = closing ? 1 : 0;
    }
    port_exit_critical();
}

/* 查询对象关闭状态 */
int obj_is_closing(obj_t *obj)
{
    if (!obj) return 0;

    port_enter_critical();
    int closing = obj->closing ? 1 : 0;
    port_exit_critical();

    return closing;
}

/* 获取对象引用计数 */
uint32_t obj_get_ref_count(obj_t *obj)
{
    if (!obj) return 0;

    port_enter_critical();
    uint32_t ref_count = obj->ref_count;
    port_exit_critical();

    return ref_count;
}

/* 统计指定类型容器中的对象数量 */
uint32_t obj_get_count(obj_type_t type)
{
    if (type == OBJ_TYPE_NONE || type >= OBJ_TYPE_MAX) return 0;

    ensure_container_init();

    obj_container_t *container = get_container(type);
    if (!container) return 0;

    port_enter_critical();
    uint32_t count = list_len(&container->object_list);
    port_exit_critical();

    return count;
}

/* 遍历指定类型的所有对象，回调返回非零时停止 */
void obj_foreach(obj_type_t type, obj_foreach_cb callback, void *arg)
{
    if (!callback) return;
    if (type == OBJ_TYPE_NONE || type >= OBJ_TYPE_MAX) return;

    ensure_container_init();

    obj_container_t *container = get_container(type);
    if (!container) return;

    uint32_t count = obj_get_count(type);
    if (count == 0) return;

    obj_t **snapshot = (obj_t **)port_malloc(sizeof(obj_t *) * count);
    if (!snapshot) {
        port_debug("[OBJ] foreach snapshot alloc failed, type=%d count=%u\n", type, count);
        return;
    }

    uint32_t used = 0;
    port_enter_critical();
    list_node_t *pos;
    list_for_each(pos, &container->object_list) {
        if (used >= count) break;
        obj_t *obj = list_entry(pos, obj_t, list);
        if (obj->closing) continue;
        obj->ref_count++;
        snapshot[used++] = obj;
    }
    port_exit_critical();

    int stop = 0;
    for (uint32_t i = 0; i < used; i++) {
        if (!stop && callback(snapshot[i], arg) != 0) {
            stop = 1;
        }
        obj_release(snapshot[i]);
    }

    port_free(snapshot);
}
