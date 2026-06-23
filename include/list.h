/**
 * @file        list.h
 * @brief       独立双向循环链表（Intrusive List）
 *
 * 参考 Linux 内核 list.h 与 RT-Thread rtservice.h 设计。
 * 零 RTOS 依赖，仅需 <stddef.h>，可跨 RT-Thread / FreeRTOS / 裸机使用。
 *
 * 核心设计：节点嵌入宿主结构体，通过 container_of 反推宿主地址，
 * 全部操作实现为 static inline，零函数调用开销。
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-05-29     longboazhi   Initial version
 */

#ifndef FRAMEWORK_LIST_H
#define FRAMEWORK_LIST_H

#include <stddef.h>   /* offsetof, size_t, NULL */

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 数据结构 ==================== */

/**
 * 双向循环链表节点
 *
 * 用法：将此结构体嵌入到你的数据结构的第一个字段（或其他字段），
 * 然后通过 list_entry() 反推宿主结构体地址。
 *
 * @code
 * struct my_struct {
 *     list_node_t node;  // 链表节点（可以是任意字段，不要求第一个）
 *     int data;
 * };
 * @endcode
 */
typedef struct list_node {
    struct list_node *next;
    struct list_node *prev;
} list_node_t;

/* 链表头与链表节点使用同一类型，方便统一操作 */
typedef list_node_t list_t;

/* ==================== 初始化 ==================== */

/**
 * 初始化链表头（空链表：next 和 prev 都指向自己）
 * @param head  链表头指针
 */
static inline void list_init(list_t *head)
{
    head->next = head;
    head->prev = head;
}

/* ==================== 基本操作 ==================== */

/**
 * 判断链表是否为空
 * @param head  链表头
 * @return 1=空，0=非空
 */
static inline int list_is_empty(const list_t *head)
{
    return head->next == head;
}

/**
 * 在 node 之后插入 new_node
 *
 * @code
 * head → A → B → head
 * list_insert_after(head, N)  →  head → N → A → B → head
 * @endcode
 */
static inline void list_insert_after(list_node_t *node, list_node_t *new_node)
{
    new_node->next       = node->next;
    new_node->prev       = node;
    node->next->prev     = new_node;
    node->next           = new_node;
}

/**
 * 在 node 之前插入 new_node（等效于在 node->prev 之后插入）
 */
static inline void list_insert_before(list_node_t *node, list_node_t *new_node)
{
    list_insert_after(node->prev, new_node);
}

/**
 * 从链表中移除 node
 *
 * @note 只断开链接，不释放内存。调用者需自行管理 node 的生命周期。
 * @note 移除后 node->next 和 node->prev 保留原值（不置 NULL），
 *       以便 list_for_each_safe 安全遍历。
 */
static inline void list_remove(list_node_t *node)
{
    node->next->prev = node->prev;
    node->prev->next = node->next;
}

/**
 * 在链表末尾添加节点
 */
static inline void list_push_back(list_t *head, list_node_t *node)
{
    list_insert_before(head, node);
}

/**
 * 在链表头部添加节点
 */
static inline void list_push_front(list_t *head, list_node_t *node)
{
    list_insert_after(head, node);
}

/**
 * 获取并移除链表头部节点
 * @return 节点指针，空链表返回 NULL
 */
static inline list_node_t *list_pop_front(list_t *head)
{
    if (list_is_empty(head)) {
        return NULL;
    }
    list_node_t *node = head->next;
    list_remove(node);
    return node;
}

/* ==================== container_of ==================== */

/**
 * 从成员指针反推宿主结构体指针
 *
 * 这是所有链表遍历宏的基础。
 * 编译期计算偏移量，零运行时开销。
 *
 * @param ptr     成员指针
 * @param type    宿主结构体类型
 * @param member  成员名称
 * @return 宿主结构体指针
 */
#ifndef list_entry
#define list_entry(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))
#endif

/* ==================== 遍历宏 ==================== */

/**
 * 遍历链表节点
 *
 * @param pos   游标变量（list_node_t* 类型）
 * @param head  链表头
 *
 * @code
 * list_node_t *pos;
 * list_for_each(pos, &my_list) {
 *     // 处理 pos 指向的节点
 * }
 * @endcode
 */
#define list_for_each(pos, head) \
    for (pos = (head)->next; pos != (head); pos = pos->next)

/**
 * 安全遍历链表节点（允许在遍历过程中删除当前节点）
 *
 * @param pos  游标
 * @param n    临时存储下一个节点
 * @param head 链表头
 */
#define list_for_each_safe(pos, n, head) \
    for (pos = (head)->next, n = pos->next; pos != (head); pos = n, n = pos->next)

/**
 * 遍历宿主结构体（通过 list_node_t 成员）
 *
 * @param pos     宿主结构体指针（游标）
 * @param head    链表头
 * @param member  链表节点在宿主结构体中的成员名称
 *
 * @code
 * struct my_struct *entry;
 * list_for_each_entry(entry, &my_list, node) {
 *     // 处理 entry
 * }
 * @endcode
 */
/*
 * 便携版本：显式传入宿主类型，不依赖 GNU typeof。
 */
#define list_for_each_entry_t(pos, head, type, member) \
    for (pos = list_entry((head)->next, type, member); \
         &pos->member != (head); \
         pos = list_entry(pos->member.next, type, member))

/**
 * 安全遍历宿主结构体（允许删除当前元素）
 */
#define list_for_each_entry_safe_t(pos, n, head, type, member) \
    for (pos = list_entry((head)->next, type, member), \
         n   = list_entry(pos->member.next, type, member); \
         &pos->member != (head); \
         pos = n, n = list_entry(n->member.next, type, member))

#if defined(__GNUC__)
/*
 * GNU C 兼容别名：保留原调用形式。
 */
#define list_for_each_entry(pos, head, member) \
    for (pos = list_entry((head)->next, typeof(*(pos)), member); \
         &pos->member != (head); \
         pos = list_entry(pos->member.next, typeof(*(pos)), member))

#define list_for_each_entry_safe(pos, n, head, member) \
    for (pos = list_entry((head)->next, typeof(*(pos)), member), \
         n   = list_entry(pos->member.next, typeof(*(pos)), member); \
         &pos->member != (head); \
         pos = n, n = list_entry(n->member.next, typeof(*(n)), member))
#endif

/* ==================== 工具宏 ==================== */

/**
 * 获取链表长度（遍历计数，O(n)）
 */
static inline unsigned int list_len(const list_t *head)
{
    unsigned int count = 0;
    const list_node_t *pos;
    for (pos = head->next; pos != head; pos = pos->next) {
        count++;
    }
    return count;
}

/**
 * 链表头静态初始化宏
 *
 * @code
 * static list_t my_list = LIST_HEAD_INIT(my_list);
 * @endcode
 */
#define LIST_HEAD_INIT(head) { &(head), &(head) }

/**
 * 声明并初始化一个链表头
 *
 * @code
 * static LIST_HEAD(my_list);  // 等价于 list_t my_list; + list_init(&my_list);
 * @endcode
 */
#define LIST_HEAD(name) list_t name = { &(name), &(name) }

#ifdef __cplusplus
}
#endif

#endif /* FRAMEWORK_LIST_H */
