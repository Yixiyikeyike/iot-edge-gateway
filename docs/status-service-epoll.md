# 状态服务改造：select → epoll + 固定线程池

## 一、改造前的问题

网关自带的 TCP 状态服务（`8080` 端口，HTTP 返回 JSON）的原始实现：

- 用 `select()` 只监听监听套接字；
- `accept()` 后直接在状态服务线程里 `recv → 生成 JSON → send → close`；
- 一次只能完整处理一个客户端，其他连接留在 listen backlog（原来只有 4）里；
- 客户端只发一半请求时，会通过 `SO_RCVTIMEO=2s` 卡住整个服务 2 秒。

### 基线数据（改造前，QEMU vexpress-a15，2 核/1GB，4 个模拟设备）

| 并发客户端 | 成功请求 | 错误 | QPS | P50 | P99 |
|---:|---:|---:|---:|---:|---:|
| 1 | 350（3.0s） | 0 | 116.5 | 5.88ms | 11.89ms |
| 4 | 2124（3.01s） | 0 | 706.4 | 5.50ms | 7.40ms |
| 16 | 717（6.03s） | **12（超时）** | 118.9 | 6.96ms | 32.37ms |

16 并发时出现了 12 个 `TimeoutError`，且因为超时测试实际被拉长到 6 秒；说明旧实现无法正常承接多客户端。

## 二、改造后的架构

```
                    ┌──────────────────────────────┐
    多个客户端 ─────▶│        epoll 线程（Reactor）    │
                    │  listen fd / client fd /       │
                    │  eventfd（worker 完成通知）      │
                    └───────┬──────────────▲─────────┘
                            │ 任务队列       │ 结果队列 + eventfd
                            ▼               │
                    ┌───────────────────────┴──────┐
                    │ 有界任务队列（互斥锁+条件变量）  │
                    └───────────────┬──────────────┘
                                    ▼
                    ┌─────────────┬─────────────┐
                    │ worker 1    │ worker 2    │
                    │ 生成 JSON    │ 生成 JSON    │
                    └─────────────┴─────────────┘
```

### 关键设计

| 点 | 做法 |
|---|---|
| 非阻塞接入 | 监听 socket 非阻塞，`accept4(SOCK_NONBLOCK|SOCK_CLOEXEC)`；listen backlog 128 |
| 连接表 | 固定 `STATUS_MAX_CONNS = 64` 个槽位，保存读缓冲、写缓冲、状态、最后活跃时间 |
| 连接状态 | `READING → WAITING（worker 处理中）→ WRITING（发响应）→ close` |
| HTTP 解析 | 非阻塞 `recv`，按 `\r\n\r\n` 判断请求头结束；支持半包；超过读缓冲或空闲超时关闭 |
| 连接编号 | 每个槽位有 generation（`gen`），worker 结果只投递给同一代连接；防止连接关闭后槽位被复用造成“错发” |
| worker 不碰 fd | worker 只生成完整 HTTP 响应并放入结果队列；accept/read/send/close 全部由 Reactor 完成 |
| 有界队列 | 任务队列 128、结果队列 256；满时关闭/丢弃，不无限占用内存 |
| Reactor 唤醒 | worker 完成后写 `eventfd`，epoll 监听 eventfd，不轮询 |
| 输出缓冲 | `send` 可能只发一部分；EAGAIN 时注册 `EPOLLOUT`，由 Reactor 继续发 |
| 客户端断开 | `send(..., MSG_NOSIGNAL)`，不触发 SIGPIPE；客户端关闭后由 Reactor 回收槽位 |
| 空闲清理 | 每约 1 秒扫描一遍连接，超过 30 秒不活跃就关闭 |
| 线程安全 | 设备/执行器/心跳/队列都走原有锁或快照；告警计数和 MQTT 连接标志改成 `_Atomic`/原子读写 |

> 这次只改状态服务（`src/status_srv.c`）和两个并发读的小标志（`alarm.c`、`mqtt_client.c`），
> MQTT、存储、采集、告警的线程模型没有变：长生命周期任务仍然用固定工作线程。

## 三、改造后验证

同一台 QEMU（a15，2 核，1GB，4 个模拟设备），相同压测脚本：

| 并发客户端 | 成功请求 | 错误 | QPS | P50 | P99 |
|---:|---:|---:|---:|---:|---:|
| 1 | 250（3.0s） | 0 | 83.2 | 6.52ms | 13.55ms |
| 4 | 1678（3.01s） | 0 | 558.1 | 5.70ms | 11.79ms |
| 16 | 2241（3.02s） | 0 | 741.5 | 20.21ms | 34.30ms |
| 64 | 2183（3.08s） | 0 | 708.0 | 86.75ms | 112.44ms |

### 30 秒并发稳定性（16 客户端）

- 成功 19,903 次，错误 0
- 平均 662.9 QPS
- P50 23.44ms，P95 30.84ms，P99 36.17ms
- 网关进程 RSS：3808KB → 3812KB（基本不变）
- `status_service.requests`：6378 → 26282
- 结束后 `active_connections` 回到 1（当前这次查询自己），`result_queue_drops = 0`

### 在 vexpress-a9 上验证

项目当前的主要运行环境是 vexpress-a9，因此在 a9 上复测了同一份新状态服务（1 核 / 512M，4 个模拟设备，epoll + 2 worker）：

| 并发客户端 | 成功请求 | 错误 | QPS | P50 | P95 | P99 |
|---:|---:|---:|---:|---:|---:|---:|
| 16 | 1241（3.04s） | 0 | 408.5 | 38.09ms | 53.49ms | 64.87ms |
| 64 | 1409（3.13s） | 0 | 449.8 | 139.05ms | 159.18ms | 167.68ms |

慢客户端、超大请求和 20 次客户端立即断开的测试也在 a9 上通过：`active_connections` 回到 1，无崩溃。

a9 只有 1 个 vCPU，且 QEMU 为 TCG 软件模拟，绝对 QPS 低于 a15 属于预期；重点是并发下无超时、无错误、连接和内存正常回收。

### 异常场景测试

| 场景 | 结果 |
|---|---|
| 一个客户端只发半个请求并挂住 | 其他请求 4.5ms 返回；`active_connections=2`，证明两个连接独立 |
| 请求头超过 2KB 且没有结束标记 | 服务端关闭该连接（客户端 recv 返回 EOF），不影响其他请求 |
| 20 个客户端发完请求立即断开 | 无崩溃；之后 `active_connections` 回到 1 |
| 空闲连接 | 30 秒后由 Reactor 清理 |

测试脚本：`edge-gateway/tests/bench_status.py`、`edge-gateway/tests/test_status_epoll.py`。状态 JSON 新增：

```json
"status_service": {
  "mode": "epoll+thread_pool",
  "workers": 2,
  "max_connections": 64,
  "active_connections": 1,
  "requests": 26282,
  "result_queue_drops": 0
}
```

## 四、怎么理解这份数据

- **并发连接能力明显改善**：旧实现在 16 客户端时出现超时；新实现 64 并发 0 错误。
- **1~4 并发下新实现并不更快，甚至单客户端略慢**：每个请求多了“任务入队 + worker 线程 + eventfd 唤醒”的开销。
  这说明 epoll + 线程池不是无脑优化：客户端极少、请求很短时，原来的阻塞/select 实现反而更简单轻巧。
- **本项目的目标场景**是“多个监控客户端同时查询状态”，因此选择了 Reactor + 固定线程池；
  如果只有 Qt 一个客户端每秒轮询，原来的单线程 select 也足够。
- 压测运行在 QEMU TCG 上，绝对 QPS 不代表真实 ARM 板性能；主要看**并发行为、错误率、内存是否稳定**。

## 五、复现

在项目根目录执行：

```bash
# 1. 编译并重新打包镜像
bash edge-gateway/scripts/host/deploy.sh

# 2. 准备/更新 a15 镜像（可选；a9 直接使用上一步的 images）
bash edge-gateway/scripts/host/prepare-a15-images.sh

# 3. 启动网关
bash edge-gateway/scripts/host/run-demo-a15.sh   # 或 run-demo.sh（a9）

# 4. 状态服务（QEMU hostfwd 18080 -> guest 8080）
curl http://127.0.0.1:18080/
```

压测脚本位于 `edge-gateway/tests/`：`bench_status.py`（并发基准）和 `test_status_epoll.py`（慢客户端/异常场景）。
