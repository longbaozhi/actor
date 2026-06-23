# Actor 框架设计说明

本文档描述当前实现状态。更细的审查记录见 `actor_review.md`，使用说明见 `README.md`。

## 目标

Actor 框架用于把业务模块拆成独立消息处理单元：

- 每个 Actor 独占一个线程和一个消息队列。
- 模块之间通过异步消息通信，避免业务层直接共享状态。
- Actor 通过 object 系统按名称注册，可用 `actor_find()` 短暂持有引用。
- 消息数据默认自动复制，复制内存优先来自固定块池。

支持 RT-Thread / FreeRTOS 双平台。两层抽象解耦 RTOS：
`actor_port.h` 抽象日志、临界区、内存、延时、原子操作等基础原语；
`actor_osal.h` 抽象线程、消息队列、互斥锁、信号量等 IPC 原语。
`actor.c` / `message_bus.c` 通过 `os_*` / `port_*` 接口工作，不直接依赖任何 RTOS API。

## 文件职责

| 文件 | 职责 |
|------|------|
| `include/actor.h` | Actor 公共 API、消息结构、配置结构 |
| `include/actor_err.h` | 错误码定义 (actor_err_t) + actor_err_str() |
| `include/message_bus.h` | Pub-Sub 消息总线 API |
| `include/object.h` | 对象系统 API、对象基类、引用计数接口 |
| `include/list.h` | 独立双向循环链表 |
| `include/actor_osal.h` | OS IPC 抽象层：线程/队列/互斥锁/信号量/时间 |
| `include/actor_port.h` | 基础原语：日志、临界区、内存、延时、原子操作 |
| `include/actor_cfg.h` | 用户可调配置 (Actor + Bus) |
| `src/actor.c` | 生命周期、线程入口、消息发送、块池 |
| `src/message_bus.c` | 消息总线实现 |
| `src/object.c` | 对象注册、查找、关闭状态、遍历 |
| `src/list.c` | 链表占位 |
| `docs/` | 设计文档、审查报告、测试覆盖报告 |

## 生命周期

### create

`actor_create()` 完成：

1. 分配 Actor 控制块。
2. 应用默认栈、优先级、队列长度。
3. 创建消息队列、生命周期互斥锁、停止同步信号量。
4. 设置私有状态；外部传入则不释放，框架分配则 destroy 时释放。
5. 注册到 object 系统，初始引用计数为 1，表示容器持有者引用。

### start

`actor_start()` 在生命周期互斥锁内检查状态，创建并启动 Actor 线程。启动前会清理可能遗留的停止信号量。

### stop

`actor_stop()` 设置 `running=0`，发送内部消息唤醒线程，并等待停止信号量。线程退出后会置 `stopped=1`、清空线程句柄并释放停止信号量。

stop 成功后，框架会清空队列中未处理的残留消息，避免再次 start 时处理过期数据。stop 超时返回 `ACTOR_ERR_TIMEOUT`，此时禁止继续 destroy。

### destroy

`actor_destroy()` 要求 Actor 已停止。销毁流程：

1. 标记 object 为 closing，阻止新的 `actor_find()` / `obj_find_ref()` 进入。
2. 等待外部借用引用释放，只保留容器所有者引用。
3. 如果等待超时，恢复 closing 状态并返回 `ACTOR_ERR_TIMEOUT`。
4. 注销 object，释放容器所有者引用。
5. 清空队列残留消息，删除队列、信号量、互斥锁。
6. 释放框架自分配状态和 Actor 控制块。

## 引用规则

`actor_find()` 返回的是持引用的 Actor，使用完必须调用 `actor_release()`。

推荐发送方式：

```c
actor_send_event_by_name("light", LIGHT_CMD_SWITCH, &data, sizeof(data));
```

或：

```c
actor_t *actor = actor_find("light");
if (actor) {
    actor_send_event(actor, LIGHT_CMD_SWITCH, &data, sizeof(data));
    actor_release(actor);
}
```

不建议业务模块长期缓存未持引用的裸 `actor_t *`。如果确实是 `actor_create()` 返回的所有者指针，可以用于本模块内部生命周期管理。

## 消息所有权

`actor_send_msg()` 会值拷贝 `actor_msg_t`。数据区规则：

- `data != NULL && free_data == NULL && !(flags & MSG_FLAG_NO_COPY)`：框架自动复制数据，handler 返回后框架释放副本。
- `free_data != NULL`：发送成功后所有权转移给框架，handler 返回后调用 `free_data`。
- `MSG_FLAG_NO_COPY`：框架不复制也不释放，调用方保证数据在处理期间有效。
- 发送失败时，框架只释放自己自动分配的数据，不释放调用方传入且带 `free_data` 的数据。

`data_size > 0` 时 `data` 不能为 `NULL`。

## 块池

消息数据自动复制优先使用固定块池：

- 块大小：`ACTOR_CFG_POOL_BLOCK_SIZE`
- 块数量：`ACTOR_CFG_POOL_BLOCK_COUNT`
- 块数量上限：16，由 16 位 bitmap 管理
- 块起始地址保证 4 字节对齐

超过块大小或池耗尽时回退到堆分配。释放时会检查指针是否为块首地址，并检测 double free。

## 对象系统

object 系统提供：

- 按类型注册对象。
- 按名称查找对象。
- 引用计数保护跨生命周期访问。
- closing 状态阻止销毁期间新增引用。
- 快照式遍历，回调在临界区外执行。

`obj_foreach()` 回调不能销毁当前对象。需要销毁时应先记录目标，等遍历函数返回后再执行。

## 移植边界

框架通过两层抽象完全解耦 RTOS：

| 抽象层 | 文件 | 依赖 RTOS 的位置 |
|--------|------|-----------------|
| 基础原语 | `actor_port.h` | 仅 `#ifdef` 分支内的宏/内联函数 |
| IPC 原语 | `actor_osal.h` | 仅 `#ifdef` 分支内的内联函数 |

`list.h` 零平台依赖。`object.c` / `actor.c` / `message_bus.c` 仅通过
`port_*` 和 `os_*` 接口工作，无任何直接 RTOS API 调用。

**接入新 RTOS 只需两步：**
1. 在 `actor_port.h` 添加 `#elif` 分支，实现基础原语映射
2. 在 `actor_osal.h` 添加 `#elif` 分支，实现全部 `os_*` 内联函数

FreeRTOS 分支已作为参考实现提供。
