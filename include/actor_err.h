/**
 * @file        actor_err.h
 * @brief       Actor 框架错误码定义
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-05-29     longboazhi   Initial version
 */

#ifndef FRAMEWORK_ACTOR_ERR_H
#define FRAMEWORK_ACTOR_ERR_H

#ifdef __cplusplus
extern "C" {
#endif

typedef int actor_err_t;

/* ==================== 成功 ==================== */
#define ACTOR_OK                 0

/* ==================== 参数/输入错误 ==================== */
#define ACTOR_ERR_PARAM         -1  /* 参数无效: NULL 指针、空字符串、size=0 */

/* ==================== 已存在 ==================== */
#define ACTOR_ERR_EXIST         -2  /* 名称/ID 已存在 (register 冲突, 重复订阅) */

/* ==================== 状态错误 ==================== */
#define ACTOR_ERR_STATE         -3  /* 状态不符: 已运行/未运行/closing */

/* ==================== 资源错误 ==================== */
#define ACTOR_ERR_NOMEM         -4  /* 内存不足: malloc/calloc/realloc 失败 */
#define ACTOR_ERR_NORES         -5  /* 资源不足: 队列/线程/互斥锁创建失败, 容量满 */

/* ==================== 运行时错误 ==================== */
#define ACTOR_ERR_TIMEOUT       -6  /* 超时: stop 等待线程退出超时, destroy 等待引用释放超时 */
#define ACTOR_ERR_NOT_FOUND     -7  /* 未找到: actor 不存在, 订阅不存在, 无订阅者 */

/* ==================== 工具 ==================== */

static inline const char *actor_err_str(actor_err_t err)
{
    switch (err) {
    case ACTOR_OK:           return "OK";
    case ACTOR_ERR_PARAM:    return "ERR_PARAM";
    case ACTOR_ERR_EXIST:    return "ERR_EXIST";
    case ACTOR_ERR_STATE:    return "ERR_STATE";
    case ACTOR_ERR_NOMEM:    return "ERR_NOMEM";
    case ACTOR_ERR_NORES:    return "ERR_NORES";
    case ACTOR_ERR_TIMEOUT:  return "ERR_TIMEOUT";
    case ACTOR_ERR_NOT_FOUND:return "ERR_NOT_FOUND";
    default:                 return "UNKNOWN";
    }
}

#ifdef __cplusplus
}
#endif

#endif
