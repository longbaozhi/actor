# 基于actor的message bus设计

基于actor框架设计一套event_id寻址的pub-sub总线。

## 设计目标

- event_id hash O(1) 查找，链表法解决冲突
- 静态分配为主，subscriber数组支持有限扩容
- 同步publish（无router），publisher直接遍历subscribers发送
- 内嵌object，可注册到对象系统统一管理
- 小规模优化：订阅事件数≤16，每事件订阅者≤4，hash桶=8

## 结构体

```c
event_subscription_t:
  event_id               // 事件ID
  subscribers[]          // 订阅者actor指针数组
  subscriber_count       // 当前订阅者数
  subscriber_capacity    // 数组容量（初始2，翻倍至最大4）
  next                   // hash冲突链表

message_bus_t:
  parent (obj_t)         // 内嵌object，支持命名查找
  subscriptions[]        // 订阅数组（线性分配）
  hash_buckets[8]        // hash桶
  subscription_count     // 当前订阅数
  subscription_capacity  // 最大订阅数(16)
  mutex                  // 保护subscribe/unsubscribe
  running                // 运行标志
  // 统计
  published_count        // 发布次数
  dropped_count          // 无订阅者丢弃次数
  error_count            // 发送失败次数
  hash_collisions        // hash冲突次数
```

## API

```
bus_create(bus, config)                    // 创建，分配资源
bus_start(bus)                             // 标记运行
bus_subscribe(bus, event_id, actor)        // 订阅
bus_unsubscribe(bus, event_id, actor)      // 取消订阅
bus_publish(bus, event_id, data, size)     // 发布到所有订阅者
bus_stop(bus)                              // 停止
bus_destroy(bus)                           // 销毁
bus_get_stats(bus, stats)                  // 读取统计
```

## publish流程（同步，无router）

```
bus_publish(event_id, data, size):
  mutex锁
    hash查找 → 找到subscription
    snapshot subscribers[] 副本
  解锁
  
  遍历snapshot:
    actor_send_event(subscriber, event_id, data, size)
    成功 → published_count++
    失败 → error_count++
  
  无订阅者 → dropped_count++
```

## 并发模型

- mutex串行化 subscribe/unsubscribe
- publish snapshot后释放锁，发送时不持锁（热路径优先）
- 安全约定：先 bus_stop() 再 destroy subscriber，避免 UAF
- 单核ARM Cortex-M4，无真正并行竞争

## 扩容策略

subscriber数组: 初始2 → 4（翻倍扩容，本项目基本不触发）

```
sub_count == capacity && capacity < max_per_event:
  new_cap = capacity * 2
  if new_cap > max_per_event: new_cap = max_per_event
  subscribers = realloc(subscribers, new_cap * sizeof(actor_t*))
```

## 配置宏

```c
#define BUS_HASH_BUCKETS            8   // hash桶数（2的幂）
#define BUS_MAX_SUBSCRIPTIONS      16   // 最大订阅事件数
#define BUS_MAX_SUBSCRIBERS_PER_EVENT 4   // 每事件最大订阅者
#define BUS_SUBSCRIBER_INIT_CAP    2   // 订阅者数组初始容量
```
