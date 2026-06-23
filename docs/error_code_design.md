# Actor 框架错误码设计

## 现状问题

所有 API 返回 `int`，错误码用裸数字：
```
return -1;  // 可能是: 参数无效/空指针/名字冲突/通用失败
return -2;  // 可能是: 内存不足/已运行/未运行/容量满
return -3;  // 可能是: 超时/未找到/引用未释放
```
同一个码在不同函数里语义不同，调用方无法判断错误类型。

## 设计方案

### 设计原则

面向调用方的粗粒度分类——只区分"怎么处理"，不区分"哪个模块"：

| 调用方看到 | 应该做的 |
|-----------|---------|
| `ACTOR_ERR_PARAM` | 修代码（传参有 bug） |
| `ACTOR_ERR_EXIST` | 换名称/检查重复（可恢复的运行时冲突） |
| `ACTOR_ERR_STATE` | 调时序（操作顺序不对） |
| `ACTOR_ERR_NOMEM` | 降级/减配/加大堆 |
| `ACTOR_ERR_NORES` | 降级/减配/调整 RTOS 上限 |
| `ACTOR_ERR_TIMEOUT` | 检查目标对象是否卡死 |
| `ACTOR_ERR_NOT_FOUND` | 检查名称拼写/注册顺序 |

调用方不需要知道是 actor 还是 bus 返回的。模块内部的详细原因通过 `port_debug` 日志输出。

### 实现

统一 `typedef int actor_err_t`，定义公共语义码（不区分模块）。

### 错误码定义（放在 `actor_err.h`）

```c
#ifndef FRAMEWORK_ACTOR_ERR_H
#define FRAMEWORK_ACTOR_ERR_H

typedef int actor_err_t;

/* ==================== 成功 ==================== */
#define ACTOR_OK                    0

/* ==================== 参数/输入错误 ==================== */
#define ACTOR_ERR_PARAM            -1   /* 参数无效: NULL 指针、空字符串、size=0 */
#define ACTOR_ERR_EXIST            -2   /* 名称/ID 已存在 (register 冲突, 重复订阅) */

/* ==================== 状态错误 ==================== */
#define ACTOR_ERR_STATE            -3   /* 状态不符: 已运行/未运行/closing */

/* ==================== 资源错误 ==================== */
#define ACTOR_ERR_NOMEM            -4   /* 内存不足: malloc/calloc/realloc 失败 */
#define ACTOR_ERR_NORES            -5   /* 资源不足: 队列/线程/互斥锁创建失败, 容量满 */

/* ==================== 运行时错误 ==================== */
#define ACTOR_ERR_TIMEOUT          -6   /* 超时: stop 等待线程退出超时, destroy 等待引用释放超时 */
#define ACTOR_ERR_NOT_FOUND        -7   /* 未找到: actor 不存在, 订阅不存在, 无订阅者 */

#endif
```

### 语义映射表

| 宏 | 值 | 语义 | 适用场景 |
|----|-----|------|---------|
| `ACTOR_OK` | 0 | 成功 | 所有函数 |
| `ACTOR_ERR_PARAM` | -1 | 参数无效 | NULL 指针, name 为空, handler=NULL, size 不一致 |
| `ACTOR_ERR_EXIST` | -2 | 已存在 | obj_register 名字冲突, subscribe 重复 |
| `ACTOR_ERR_STATE` | -3 | 状态不符 | already running, not running, is closing, 未启动就 publish |
| `ACTOR_ERR_NOMEM` | -4 | 内存不足 | malloc/calloc/realloc 失败 |
| `ACTOR_ERR_NORES` | -5 | 资源不足 | mq/mutex/sem 创建失败, capacity 满, thread_create 失败 |
| `ACTOR_ERR_TIMEOUT` | -6 | 超时 | stop 等线程退出, destroy 等引用释放 |
| `ACTOR_ERR_NOT_FOUND` | -7 | 未找到 | actor_find 找不到, unsubscribe 无订阅, publish 无订阅者 |

### 各函数映射

#### actor.c
| 函数 | 当前 | 改为 |
|------|------|------|
| `actor_create` fail: `!out_actor \|\| !config` | -1 | `ACTOR_ERR_PARAM` |
| `actor_create` fail: no name/handler | -1 | `ACTOR_ERR_PARAM` |
| `actor_create` fail: calloc 失败 | -2 | `ACTOR_ERR_NOMEM` |
| `actor_create` fail: mq/mutex/sem 创建失败 | -2 | `ACTOR_ERR_NORES` |
| `actor_create` fail: state 有但 size=0 | -1 | `ACTOR_ERR_PARAM` |
| `actor_create` fail: state alloc 失败 | -2 | `ACTOR_ERR_NOMEM` |
| `actor_create` fail: obj_register 失败 | -1 | `ACTOR_ERR_EXIST` |
| `actor_start` fail: NULL | -1 | `ACTOR_ERR_PARAM` |
| `actor_start` fail: is_closing | -1 | `ACTOR_ERR_STATE` |
| `actor_start` fail: already running | -2 | `ACTOR_ERR_STATE` |
| `actor_start` fail: thread_create 失败 | -2 | `ACTOR_ERR_NORES` |
| `actor_stop` fail: NULL | -1 | `ACTOR_ERR_PARAM` |
| `actor_stop` fail: 超时 | -3 | `ACTOR_ERR_TIMEOUT` |
| `actor_destroy` fail: NULL | -1 | `ACTOR_ERR_PARAM` |
| `actor_destroy` fail: running | -1 | `ACTOR_ERR_STATE` |
| `actor_destroy` fail: 引用未释放 | -3 | `ACTOR_ERR_TIMEOUT` |
| `actor_send_msg` fail: NULL/参数 | -1 | `ACTOR_ERR_PARAM` |
| `actor_send_msg` fail: closing/not running | -2 | `ACTOR_ERR_STATE` |
| `actor_send_msg` fail: alloc 失败 | -2 | `ACTOR_ERR_NOMEM` |
| `actor_send_msg` fail: queue full | -3 | `ACTOR_ERR_NORES` |

#### message_bus.c
| 函数 | 当前 | 改为 |
|------|------|------|
| `bus_create` fail: NULL | -1 | `ACTOR_ERR_PARAM` |
| `bus_create` fail: alloc 失败 | -2 | `ACTOR_ERR_NOMEM` |
| `bus_create` fail: mutex/obj 创建失败 | -2 | `ACTOR_ERR_NORES` |
| `bus_create` fail: obj_register 失败 | -1 | `ACTOR_ERR_EXIST` |
| `bus_start` fail: NULL | -1 | `ACTOR_ERR_PARAM` |
| `bus_subscribe` fail: NULL | -1 | `ACTOR_ERR_PARAM` |
| `bus_subscribe` fail: capacity 满 | -2 | `ACTOR_ERR_NORES` |
| `bus_subscribe` fail: realloc 失败 | -2 | `ACTOR_ERR_NOMEM` |
| `bus_unsubscribe` fail: NULL | -1 | `ACTOR_ERR_PARAM` |
| `bus_unsubscribe` fail: 未找到 | -3 | `ACTOR_ERR_NOT_FOUND` |
| `bus_publish` fail: NULL bus | -1 | `ACTOR_ERR_PARAM` |
| `bus_publish` fail: 未启动 | -1 | `ACTOR_ERR_STATE` |
| `bus_publish` fail: 无订阅者 | -3 | `ACTOR_ERR_NOT_FOUND` |
| `bus_publish` fail: snapshot alloc | -2 | `ACTOR_ERR_NOMEM` |

### 调用方判断示例

```c
// 之前
int ret = actor_create(&a, &cfg);
if (ret != 0) {
    if (ret == -1) LOG_E("param error");
    else if (ret == -2) LOG_E("out of memory");
}

// 之后
actor_err_t ret = actor_create(&a, &cfg);
if (ret != ACTOR_OK) {
    if (ret == ACTOR_ERR_EXIST) {
        LOG_E("actor name conflict");
    } else {
        LOG_E("actor_create failed: %d", ret);
    }
}
```

## 实施步骤

1. 新建 `framework/actor/include/actor_err.h`
2. 全局替换裸数字 → 错误码宏
3. 更新 actor.h/message_bus.h 的 `@return` 文档注释
4. 测试套件适配新错误码
