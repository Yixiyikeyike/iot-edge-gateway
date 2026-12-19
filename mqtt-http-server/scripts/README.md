# 脚本说明（服务器侧）

所有脚本都在 **WSL** 里执行（路径是 `/home/dev/server` 或你的项目目录）。

---

## 启动与日常

| 脚本 | 作用 |
|---|---|
| `../run.sh` | 启动服务器（前台，Ctrl+C 退出） |
| `env-check.sh` | 检查 Python / paho-mqtt / mosquitto / 端口占用 |
| `install-deps.sh` | 一键安装依赖（需 root：`sudo bash scripts/install-deps.sh`） |
| `configure-mosquitto.sh` | 让 broker 监听 `0.0.0.0:1883`（QEMU 网关才能连上，需 root） |
| `reset.sh` | 停服务器 + 删数据库 + 重启（回到干净状态） |
| `restart-stack.sh` | 一键把 broker + 服务器 + 模拟网关都拉起来（WSL 重启后最常用） |
| `start-server.sh` | 只启动服务器并检查 8000 端口（不会重复启动） |
| `temp-high.sh` | 把模拟网关切成高温模式（45℃），用来触发上位机的报警规则 |
| `temp-normal.sh` | 把模拟网关切回常温（25℃） |
| `db_dump.py` | 查看数据库内容：各表行数、按设备分组、最近遥测/告警/指令 |

---

## 测试

| 脚本 | 作用 |
|---|---|
| `start-and-smoke-test.sh` | 拷贝项目到 `~/server` → 启动服务器 → 起模拟网关 → 看状态 |
| `test-alarm.sh` | 切到高温模式触发告警，验证 `/api/alarms` 和 `status.alarm` |
| `test-integration.sh` | **真实网关联调**：启动 QEMU，让网关连宿主机 broker，验证数据上行 |
| `run-gateway-background.sh` | 后台跑 QEMU 网关 45 秒，给宿主机留出时间发 HTTP 控制指令 |
| `../test/api_test.sh` | 用 curl 把所有 HTTP 接口打一遍（含参数校验） |
| `../test/fake_gateway.py` | 模拟网关（`--high` 触发告警），不启动 QEMU 就能测服务器 |

---

## 推荐的完整验证顺序

```bash
# 0) 环境
bash scripts/env-check.sh
sudo bash scripts/install-deps.sh          # 缺依赖才需要
sudo bash scripts/configure-mosquitto.sh   # 让 broker 监听 0.0.0.0

# 1) 干净启动
bash scripts/reset.sh

# 2) 纯服务器自测（不需要 QEMU）
python3 -u test/fake_gateway.py --interval 1 &
bash test/api_test.sh

# 3) 触发告警
bash scripts/test-alarm.sh

# 4) 真实网关联调（需要 QEMU 镜像已就绪）
bash scripts/test-integration.sh
#    或后台跑网关，同时从 Win11 发 HTTP 控制：
bash scripts/run-gateway-background.sh &
#    然后在 Windows PowerShell 里：
#    Invoke-RestMethod http://127.0.0.1:8000/api/control -Method Post `
#      -Body '{"device":"servo","value":60}' -ContentType 'application/json'

# 5) 看数据
python3 scripts/db_dump.py
```

---

## 注意

1. `configure-mosquitto.sh` 需要 root（写 `/etc/mosquitto/conf.d/`）。
2. `test-integration.sh` 依赖网关镜像在 `~/buildroot-lab/vexpress-a9/images`，
   并且网关的 `broker_uri` 会被改成 `tcp://10.0.2.2:1883`（宿主机在 QEMU NAT 里的地址）。
3. 模拟网关的输出需要 `python3 -u`（不缓冲），否则重定向到文件时看不到实时输出。
