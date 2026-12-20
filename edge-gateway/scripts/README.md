# 脚本说明

本目录存放**在宿主机（WSL）上执行**的辅助脚本，分成两类：

- `host/` —— 网关程序本身的编译、部署、测试
- `platform/` —— 从零搭建 QEMU + Buildroot 开发环境（镜像换机器时需要重跑）

> 所有 `platform/` 脚本都假定 Buildroot 源码在 `~/buildroot-lab/buildroot-2026.08.2`，
> 输出目录是 `~/buildroot-lab/vexpress-a9`（`make O=` 独立输出，不污染源码树）。

---

## host/ —— 日常开发用

| 脚本 | 作用 | 什么时候用 |
|---|---|---|
| `build.sh` | 把源码同步到 `~/gateway`，用 Buildroot 交叉工具链编译出 `gateway`/`sensor_sim`/`cmd_sim` | 改完代码后 |
| `deploy.sh` | 编译 + 更新 overlay + 重新生成 `rootfs.ext2` 镜像 | 要进虚拟机验证时 |
| `run-e2e-test.sh` | 启动 QEMU，自动登录并执行 `gw_test.sh`，导出完整测试日志 | 部署后做端到端回归 |
| `test-upload.sh` | 专门验证"上传服务器"路径：订阅 `gw/telemetry`，看网关是否把设备数据转发出去 | 验证上行转发 |
| `verify-runtime.sh` | 启动 QEMU，验证开机自启、重复启动、数据落盘、优雅退出 | 验证初始化脚本和生命周期 |
| `run-demo.sh` | 启动 a9 网关 + 3 个模拟设备（状态服务 8080 映射到宿主 18080） | 演示 / Qt 联调 |
| `run-demo-a15.sh` | 启动 a15 网关 + 3 个模拟设备（常驻） | 板级移植验证，见 `docs/board-porting.md` |
| `prepare-a15-images.sh` | 从 a9 镜像 + 内核 DTB 生成 `~/buildroot-lab/vexpress-a15/images` | 首次做 a15 移植或重建镜像后 |

典型顺序：

```bash
./build.sh          # 只编译，看看有没有语法错误
./deploy.sh         # 编译 + 打包进镜像
./run-e2e-test.sh   # 跑一遍完整功能测试
```

---

## platform/ —— 换机器时重建环境

按编号顺序执行即可（03 是"跳过 host-qemu"的优化，可选）：

| 脚本 | 作用 |
|---|---|
| `01-setup-defconfig.sh` | 用 `qemu_arm_vexpress_defconfig` 初始化独立输出目录 |
| `02-start-build.sh` | 启动完整构建（首次约 30–40 分钟，主要是编工具链） |
| `03-skip-host-qemu.sh` | **可选优化**：关掉 `host-qemu`，避免从源码编一份 QEMU（省约 20 分钟，宿主机已有 QEMU） |
| `04-add-kernel-config.sh` | 追加内核配置片段（`CONFIG_EXPERT` + `GPIO_SYSFS` + `MODULES`），让传统 `/sys/class/gpio` 可用 |
| `05-add-gateway-packages.sh` | 加入网关依赖：`sqlite`、`paho-mqtt-c`、`cjson`、`mosquitto`（broker + 客户端） |
| `99-build-progress.sh` | 查看构建进度：当前阶段、已完成包数、体积、错误 |
| `boot-and-check.sh` | 启动 QEMU 并自动登录，检查版本/GPIO/I2C/网络/模块能力 |
| `gpio-sysfs-test.sh` | 验证传统点灯流程：export → direction → value → 读回 |
| `ref-check-packages.sh` | 参考：确认 Buildroot 里某几个包是否存在及其配置项 |
| `ref-check-kernel-opts.sh` | 参考：确认内核某个 `CONFIG_*` 是否真的生效 |

> `platform/linux-lab.fragment` 是 `04-add-kernel-config.sh` 使用的内核配置片段，
> 单独放一份方便你直接看/改。

---

## 注意事项

1. **所有脚本都要求在 WSL 里运行**（路径是 `/home/dev/...`），不要在 Windows PowerShell 里直接跑。
2. 脚本里的代理地址 `http://172.22.224.1:7897` 是这台机器上 Clash 的地址，
   换机器或 Clash 关了需要改（或者删掉那几行 `export *_proxy`）。
3. `deploy.sh` 会修改 `~/buildroot-lab/vexpress-a9/.config` 里的 `BR2_ROOTFS_OVERLAY`，
   指向 `~/gateway/overlay`。
