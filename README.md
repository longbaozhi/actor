# Actor 框架

基于 Actor 模型的轻量级消息驱动框架，支持 RT-Thread / FreeRTOS，提供模块间异步通信 + pub-sub 消息总线。

## 架构

```
include/
  actor.h        - Actor API + 类型定义
  actor_err.h    - 错误码定义 (actor_err_t + actor_err_str)
  message_bus.h  - Pub-Sub 消息总线 API
  object.h       - 对象系统 API
  list.h         - 双向循环链表（零平台依赖）
  actor_osal.h   - OS 抽象层：线程/队列/互斥锁/信号量 IPC
  actor_port.h   - 平台抽象：日志/临界区/内存/延时/原子操作
  actor_cfg.h    - 用户配置 (15 项可调参数)
src/
  actor.c        - Actor 实现（消息驱动、生命周期、块池）
  message_bus.c  - 消息总线实现
  object.c       - 对象注册/注销/查找/遍历
  list.c         - 链表占位
docs/
  design.md / bus_design.md / error_code_design.md
```

## 快速开始

```c
#include "actor.h"

static void my_handler(void *state, const actor_msg_t *msg) {
    switch (msg->msg_id) {
    case 1:  /* 业务逻辑 */  break;
    }
}

void app_init(void) {
    actor_t *a;
    actor_config_t cfg = { .name = "my", .handler = my_handler };
    if (actor_create(&a, &cfg) != ACTOR_OK) return;
    actor_start(a);

    actor_err_t ret = actor_send_event(a, 1, "hello", 5);
    if (ret != ACTOR_OK)
        port_printf("send failed: %s\n", actor_err_str(ret));

    actor_t *ref = actor_find("my");
    if (ref) {
        actor_send_event(ref, 3, NULL, 0);
        actor_release(ref);
    }
}
```

## API

### Actor 生命周期

```c
actor_err_t  actor_create(actor_t **out, const actor_config_t *cfg);
actor_err_t  actor_start(actor_t *actor);
actor_err_t  actor_stop(actor_t *actor);
actor_err_t  actor_destroy(actor_t *actor);
```

### 通信

```c
actor_err_t  actor_send_msg(actor_t *receiver, const actor_msg_t *msg, int timeout_ms);
actor_err_t  actor_send_event(actor_t *receiver, uint32_t id, const void *data, uint32_t size);
actor_err_t  actor_send_event_by_name(const char *name, uint32_t id, const void *data, uint32_t size);
```

### 工具

```c
actor_t     *actor_find(const char *name);
void         actor_release(actor_t *actor);
const char  *actor_get_name(actor_t *actor);
int          actor_is_running(actor_t *actor);
void         actor_pool_dump(void);
const char  *actor_err_str(actor_err_t err);    /* 错误码 → 字符串 */
```

### Message Bus (Pub-Sub)

```c
actor_err_t  message_bus_create(message_bus_t **out, const bus_config_t *cfg);
actor_err_t  message_bus_start(message_bus_t *bus);
actor_err_t  message_bus_subscribe(message_bus_t *bus, uint32_t event_id, actor_t *sub);
actor_err_t  message_bus_unsubscribe(message_bus_t *bus, uint32_t event_id, actor_t *sub);
actor_err_t  message_bus_publish(message_bus_t *bus, uint32_t event_id, const void *data, uint32_t size);
actor_err_t  message_bus_stop(message_bus_t *bus);
actor_err_t  message_bus_destroy(message_bus_t *bus);
actor_err_t  message_bus_get_stats(message_bus_t *bus, bus_stats_t *out);
```

### 错误码

| 宏 | 语义 |
|----|------|
| `ACTOR_OK` | 成功 |
| `ACTOR_ERR_PARAM` | 参数无效 |
| `ACTOR_ERR_EXIST` | 名称/ID 已存在 |
| `ACTOR_ERR_STATE` | 状态不符 |
| `ACTOR_ERR_NOMEM` | 内存不足 |
| `ACTOR_ERR_NORES` | 资源不足 |
| `ACTOR_ERR_TIMEOUT` | 超时 |
| `ACTOR_ERR_NOT_FOUND` | 未找到 |

调用方通过 `actor_err_str(err)` 可转为可读字符串。

### 消息标志 (actor_msg_t.flags)

```
MSG_FLAG_NONE     0x00   默认，数据自动复制（走块池）
MSG_FLAG_NO_COPY  0x01   零拷贝，调用者保证数据持久有效
```

## 配置

| 宏 | 默认 | 说明 |
|----|------|------|
| `ACTOR_CFG_DEBUG_LOG` | 1 | 生命周期日志 |
| `ACTOR_CFG_POOL_STAT` | 1 | 池统计 + dump |
| `ACTOR_CFG_POOL_WARN` | 1 | 池耗尽/超块告警 |
| `ACTOR_CFG_USE_ATOMIC` | 0 | 0=临界区 1=C11 `_Atomic` |
| `ACTOR_CFG_POOL_BLOCK_SIZE` | 64 | 池块大小（字节） |
| `ACTOR_CFG_POOL_BLOCK_COUNT` | 16 | 块数量 |
| `ACTOR_CFG_DEFAULT_STACK` | 2048 | 默认线程栈 |
| `ACTOR_CFG_DEFAULT_PRIORITY` | 10 | 默认优先级 |
| `ACTOR_CFG_DEFAULT_QUEUE` | 8 | 默认队列容量 |
| `ACTOR_CFG_MQ_RECV_TICK_MS` | 200 | mq_recv 超时(ms) |
| `ACTOR_CFG_NAME_MAX` | 16 | 对象名最大长度 |
| `ACTOR_CFG_OBJ_TYPE_MAX` | 8 | 最大对象类型数 |
| `BUS_HASH_BUCKETS` | 8 | 总线 hash 桶数 |
| `BUS_MAX_SUBSCRIPTIONS` | 16 | 最大订阅事件数 |
| `BUS_MAX_SUBSCRIBERS_PER_EVENT` | 4 | 每事件最大订阅者 |

## 平台抽象层

框架通过两层抽象解耦 RTOS：

| 层 | 文件 | 职责 |
|----|------|------|
| 基础原语 | `actor_port.h` | 日志、临界区、内存、延时、原子操作 |
| IPC 原语 | `actor_osal.h` | 线程、消息队列、互斥锁、信号量、时间工具 |

**actor_port.h** 通过 `__has_include("rtconfig.h")` 自动检测 RT-Thread，
也可通过 `-DACTOR_PORT_FREERTOS` 手动选择 FreeRTOS。

**actor_osal.h** 随 `actor_port.h` 的平台宏自动分流 IPC 后端实现。
所有 `os_*` 函数为 `static inline`，零额外调用开销。

| port 接口 | RT-Thread | FreeRTOS |
|-----------|-----------|----------|
| `port_printf` | `rt_kprintf` | user-supplied |
| `port_malloc/calloc/realloc/free` | `rt_malloc/calloc/realloc/free` | `pvPortMalloc` + 手动实现 |
| `port_enter/exit_critical` | `rt_enter/exit_critical` | `taskENTER/EXIT_CRITICAL` |
| `port_delay_ms` | `rt_thread_mdelay` | `vTaskDelay` |

| osal 接口 | RT-Thread | FreeRTOS |
|-----------|-----------|----------|
| `os_thread_create/startup/delete/self` | `rt_thread_*` | `xTaskCreate` / `vTaskDelete` |
| `os_mq_create/send/recv/delete` | `rt_mq_*` | `xQueueCreate/Send/Receive` |
| `os_mutex_create/take/release/delete` | `rt_mutex_*` | `xSemaphoreCreateMutex/Take/Give` |
| `os_sem_create/take/release/delete` | `rt_sem_*` | `xSemaphoreCreateCounting/Take/Give` |
