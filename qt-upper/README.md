# Qt 上位机（Edge Gateway Upper）

基于 Qt 6（Widgets + Network）的桌面监控程序，用于查看物联网边缘网关的实时数据和历史曲线，并下发执行器控制指令。

- 每秒轮询服务器 HTTP 接口，显示当前选中设备的温度/湿度、在线状态、告警状态
- 顶部设备下拉框切换任意远端 MQTT 设备（设备列表来自 `/api/devices`）
- 每个设备独立缓存 120 个历史样本，曲线随设备切换
- 支持高温规则（按设备独立判断）、喇叭/舵机控制、历史查询、CSV 导出
- 支持 `--device <设备名>` 启动参数

![多设备界面（真实 STM32 节点）](../docs/screenshots/real-stm32-node.png)

---

## 一、系统位置

```
┌──────────────┐   MQTT    ┌──────────────┐   HTTP    ┌──────────────┐
│  ARM 网关     │──────────►│  WSL 服务器   │◄─────────►│  ★ 本上位机   │
│ (QEMU)       │◄──────────│  (Python)    │           │  (Win11)     │
└──────────────┘           └──────────────┘           └──────────────┘
                                                    轮询 /api/status
                                                    下发 /api/control
```

上位机不直接连接 MQTT，只与服务器交互：

1. **看**：每秒 `GET /api/status`，更新设备列表、当前设备表格、执行器状态和曲线
2. **控**：点击按钮/滑块 → `POST /api/control` → 服务器 → MQTT → 网关
3. **记**：本地累积曲线，可按需向服务器查询历史，并导出 CSV

---

## 二、功能

| 功能 | 实现 | 代码位置 |
|---|---|---|
| 设备下拉框 | 从 `/api/status.devices[]` 自动填充，新设备自动出现 | `updateDeviceCombo()` |
| 选中设备实时数据表 | 温度、湿度、最后更新时间、在线/告警状态 | `updateSelectedDevice()` |
| 当前设备 + 网关执行器数值 | 温度/湿度大字、喇叭状态、舵机角度 | `onStatusReceived()` |
| 设备切换 | 曲线立即切换到该设备本地缓存的数据 | `onDeviceChanged()` |
| 历史曲线 | 每设备独立缓存 120 点，`QPainter` 自绘 | `curvewidget.cpp` |
| 查询历史 | `GET /api/history?device=<当前设备>&limit=120` | `onQueryHistory()` |
| 导出 CSV | 导出当前设备的内存历史，UTF-8 BOM | `onExportCsv()` |
| 高温规则 | 按设备独立判断，越过阈值触发、回落 1℃ 解除（滞回） | `applyRule()` |
| 喇叭/舵机控制 | `POST /api/control`，等待 `/api/status` 回执更新 | `onBuzzerOn/Off()`、`onSendServo()` |
| 网关在线提示 | 任一设备在线即网关在线 | `onStatusReceived()` |
| 服务器地址 | 顶部输入框，修改后立即重新轮询 | `m_urlEdit` |
| 启动参数 | `--device stm32-real-01` 启动后直接选中该设备 | `main.cpp` |

---

## 三、界面

当前界面（多设备 + 真实 STM32 节点）：

![多设备界面（选定 stm32-real-01）](../docs/screenshots/real-stm32-node.png)

高温告警状态（选定 stm32-02）：

![高温告警状态](../docs/screenshots/multi-device-stm32-02.png)

界面从上到下分为：

1. **顶栏**：服务器地址、设备下拉框、网关在线状态、查询历史、导出 CSV
2. **状态区**：当前选中设备的温度/湿度 + 网关本体的喇叭/舵机状态
3. **选中设备实时数据表**：温度、湿度、最后更新、状态（在线/告警）
4. **规则与控制**：高温阈值（每设备独立判断）、喇叭按钮、舵机滑块、下发
5. **曲线区**：当前设备的温度（红）/湿度（蓝）历史曲线

---

## 四、目录结构

```
qt-upper/
├── README.md                本文档
├── CMakeLists.txt           构建脚本
├── build.bat                一键构建（含 windeployqt 拷贝 DLL）
├── src/
│   ├── main.cpp             入口，解析 --device
│   ├── mainwindow.h/.cpp    主窗口：多设备界面 + 轮询 + 规则 + 导出
│   ├── apiclient.h/.cpp     HTTP 封装（异步、超时、错误处理）
│   └── curvewidget.h/.cpp   自绘曲线控件（QPainter）
├── scripts/
│   └── ui_drive.ps1         用 UI Automation 自动操作界面（测试用）
└── build/                   构建输出（不入库，含 Qt 运行时 DLL）
```

---

## 五、构建与运行

### 1. 依赖

| 组件 | 说明 |
|---|---|
| Qt | 6.8.x，Widgets + Network 模块 |
| MinGW | Qt 对应的 MinGW 工具链 |
| CMake | 3.20+ |

示例路径（本机）：

```text
Qt:     E:\Qt\6.8.3\mingw_64
MinGW:  E:\Qt\Tools\mingw1310_64
CMake:  E:\stm32\cubeCLT\CMake\bin\cmake.exe
```

### 2. 一键构建

```bat
cd qt-upper
build.bat
```

脚本执行：CMake 配置（MinGW Makefiles）→ 编译 → `windeployqt` 拷贝 Qt 运行时 DLL。

### 3. 手动构建

```powershell
$env:PATH = "E:\Qt\Tools\mingw1310_64\bin;E:\Qt\6.8.3\mingw_64\bin;" + $env:PATH
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_PREFIX_PATH=E:/Qt/6.8.3/mingw_64
cmake --build build -j 8
E:\Qt\6.8.3\mingw_64\bin\windeployqt.exe build\EdgeGatewayUpper.exe
```

### 4. 运行

先启动 WSL 里的服务器：

```bash
cd ~/server && ./run.sh
```

然后运行：

```bat
build\EdgeGatewayUpper.exe
build\EdgeGatewayUpper.exe --device stm32-real-01
```

默认连接 `http://127.0.0.1:8000`（WSL2 会把端口映射到 Windows 的 localhost）。

---

## 六、与服务器接口的对应

| 动作 | 服务器接口 | 说明 |
|---|---|---|
| 每秒刷新 | `GET /api/status` | 返回 `devices[]`、`actuators`、`gateway`、`stats` |
| 切换设备 | 使用状态中的 `devices[]` | 每个设备的 `online/temp/humi/alarm_active` |
| 查询历史 | `GET /api/history?device=<id>&limit=120` | 返回该设备最近 N 条遥测 |
| 告警状态 | `devices[].alarm_active` / `alarm` | 单设备告警展示 |
| 喇叭/舵机 | `POST /api/control` | body `{"device":"buzzer","value":1}` |
| 执行器回执 | `GET /api/status` 的 `actuators`/`last_ack` | 指令执行结果轮询得到 |

---

## 七、设计说明

### 1. 为什么用轮询而不是 WebSocket/SSE？

界面只需 1 秒级刷新，轮询实现简单、故障排查直接（浏览器访问同一接口即可对比）。
服务器无需维护长连接和推送状态。如果后续要求 100ms 级实时，再改用 WebSocket/SSE。

### 2. 为什么曲线自己画，不用 QtCharts？

- 减少一个模块依赖（不用打包 `Qt6Charts.dll`）；
- 两条曲线量纲不同，各自按 min/max 归一化到同一绘图区更方便；
- 需求简单，`QPainter` 足够，且代码体积更小。

### 3. 报警规则为什么要滞回？

如果温度在阈值附近抖动，简单判断会导致喇叭反复开关。实现为：

- 只在上穿阈值时触发一次；
- 回落到“阈值 - 1℃”才解除；
- 每台设备单独记录规则状态（`QSet<QString>`），互不影响。

### 4. 轮询数据为什么要按时间戳去重？

服务器 1 秒更新、上位机 1 秒轮询，节奏不完全对齐时会拿到相同的 `ts`。
按每个设备的 `ts` 去重，避免曲线出现重复台阶、CSV 出现重复行。

### 5. 请求为什么不会卡界面？

`QNetworkAccessManager` 异步调用，主线程只负责重绘；请求带 3 秒超时，服务器异常时界面能及时提示。

---

## 八、已知限制

| 限制 | 说明 | 改进方向 |
|---|---|---|
| 单网关 | 服务器当前只汇聚一个网关（设备维度已支持多设备） | 主题中加入网关 ID，状态按网关分组 |
| 轮询 1 秒 | 延迟 ≤1 秒 | 换 WebSocket / SSE 推送 |
| 曲线无时间轴刻度 | 只标数值范围 | 增加时间轴与悬停提示 |
| CSV 只导出内存中 120 条 | 完整历史需分页查询 | 导出时直接请求 `/api/history?limit=...` |
| 温度节点无湿度 | 真实 STM32 节点只接了热敏电阻，`humi` 固定 0 | 接入湿度传感器或协议增加“无湿度”标记 |
| 界面固定深色 | 无主题切换 | 增加 QSS 主题 |

---

## 九、常见问题

**Q：双击 exe 提示缺少 Qt6Core.dll？**
A：没有执行 `windeployqt`，运行 `build.bat` 或手动执行一次即可。

**Q：界面一直显示“服务器无响应”？**
A：检查 WSL 里服务器是否运行：`curl http://127.0.0.1:8000/api/health`。

**Q：网关离线？**
A：服务器超过 15 秒没有收到网关数据。检查 QEMU 是否运行、网关的 `broker_uri` 是否指向 `tcp://10.0.2.2:1883`。

**Q：点「下发」没反应？**
A：查看状态栏和服务器 `/api/commands`。若返回 503，说明服务器尚未连接 MQTT broker。
