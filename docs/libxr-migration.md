# Power Sample 全新重写规划

**目标是用 ESP32-C3、ESP-IDF v5.5.2、LibXR v2.0.1 和 XRobot 1.0.1 全新开发一套高效、安全、易用的无线开关功率计。** 普通版（Normal）采用独立发布的 XRobot 模块 `xiaoshuaijie/INA226`，Pro 版采用官方模块 `xrobot-org/INA228`，两版共用独立发布的 XRobot 模块 `xiaoshuaijie/ST7789` 以及统一的计量、安全控制、保护、存储、UI、通信与遥控器体系。

旧项目（[CQUPTHXC/wireless-switching-power-meter](https://github.com/CQUPTHXC/wireless-switching-power-meter) `85963af`）**仅作为硬件引脚、交互场景与缺陷反例参考**。本项目全面重写、**不兼容旧项目**：不读取旧 NVS、不兼容旧分区布局、不实现旧 ESP-NOW 帧、不保留旧串口命令或旧 HTTP 语义。主机与遥控器均使用全新固件并重新配对。

## 1　模块归属与交付形态

严格遵循 [xrobot 模块管理](https://github.com/xrobot-org/xrobot-skills/blob/c0c2b0d00704f2f9bad4b23bc7fdc19cedce827b/skills/xrobot/references/modules.md)、[xrobot-contrib 模块规范](https://github.com/xrobot-org/xrobot-skills/blob/c0c2b0d00704f2f9bad4b23bc7fdc19cedce827b/skills/xrobot-contrib/references/module-development.md) 与 [LibXR 编码规范](https://github.com/xrobot-org/xrobot-skills/blob/c0c2b0d00704f2f9bad4b23bc7fdc19cedce827b/skills/xrobot-contrib/references/coding-conventions.md)，三个模块均由 XRobot 按锁文件检出。各模块的接口与验证范围见下表。

| 模块 | 仓库与分发策略 | 目标角色 | 核心能力与规范要点 |
|---|---|---|---|
| `INA226` | 独立 GitHub 仓库 `https://github.com/xiaoshuaijie/INA226.git`（双分支 `dev`/`master`，准备作为 XRobot 官方子项目） | Normal 版（2 mΩ 分流） | 器件 ID 校验（`0x5449`/`0x226x`）、`Averaging`/`ConversionTime` 强类型枚举、有限 I²C 超时、`EMPTY` 非重复发布、有符号电流/功率、1000 ms 故障退避重连、Module CI + ASan/UBSan 主机测试 |
| `ST7789` | 独立 GitHub 仓库 `https://github.com/xiaoshuaijie/ST7789.git`（双分支 `dev`/`master`，准备作为 XRobot 官方子项目） | Normal / Pro 共用显示 | 必选引用（`spi`/`cs`/`dc`）+ 可选指针（`rst`/`bl`，未接填 `nullptr` 走软复位）、`Rotation` 强类型枚举、4 向非对称偏移、零堆 `WriteRect`/`FillRect`/`FillScreen`、休眠/反色/背光控制、Module CI + ASan/UBSan 主机测试 |
| `INA228` | [xrobot-org/INA228](https://github.com/xrobot-org/INA228/tree/775d0c962dc69880c1a8436525f62203fa71b23f) | Pro 版（0.5 mΩ 分流） | BSP 启动时核对厂商与器件 ID，官方驱动初始化和发布采样，应用层计算带符号功率。参数与限制见 §4.2。 |

## 2　设计输入与必须修复的参考项目缺陷

| 参考项目暴露的问题 | 新系统设计 | 验收依据 |
|---|---|---|
| 输出控制 300 ms 限频可能让关断提前返回 | 关断无条件立即执行，开通单独限频与确认；只有最高优先级 `PowerControl` 可写 `GPIO10` | 开通后 1、10、50、299 ms 分别请求关断，记录引脚电平、输出端与软件状态 |
| 轮询节拍混同为传感器有效更新速率 | 依据硬件转换完成标志（`CVRF`/`CNVRF`）、单调毫秒时间戳与样本序号；分开统计轮询率、有效采样率与显示帧率 | 未就绪时不重复累计，Normal 跳过发布，Pro 发布无效样本；总线超时、计时回绕与掉线重连无异常跳变 |
| 各入口各自开关输出，故障可被开通命令覆盖 | 统一状态机与故障锁存；心跳仅续期租约，故障恢复需条件清除 + 本机人工确认 + 新开通指令 | 故障期间连续开通、旧指令延迟到达、重连均保持关断 |
| 无线发送绑定核 1、回调执行业务、配件缺少持续心跳 | 单核优先级调度、有界消息队列、加密单播 ESP-NOW v1、显式会话/序号与租约超时自动关断 | 丢包、重复、乱序、重启与切信道逐项回归 |
| 网页 `state` 读写语义相反、界面自行取反 | 全入口统一 `enabled=true` 表示请求开通；UI 始终以主机执行结果为准并单独呈现故障码 | 本机、USB、网页、遥控并发操作收敛到一致状态 |
| 64.8 KB 全帧 Sprite 占用 SRAM 过高，屏幕与采集共享裸可变数据 | 单一 `UIManager` 任务 + 16 行 Strip Buffer（7.68 KB）+ 40 MHz SPI DMA 双缓冲 + `LatestSnapshot` 隔离 | 动画、旋屏、曲线绘制与告警期间实测最长急停关断时延与 30+ FPS 刷新 |

## 3　硬件边界与 ESP32-C3 XRobot BSP 架构

### 3.1 硬件资源映射（ESP32-C3，4 MB Flash）

| 外设 | ESP32-C3 资源 | LibXR 驱动与 `XR_REGISTER` 名称 | 备注 |
|---|---|---|---|
| 输出使能 | `GPIO10`（参考电路高有效） | `ESP32GPIO` → `power_en` | `app_main` 入口最先拉低并配置下拉，实板确认外部下拉电阻 |
| 左、中、右键 | `GPIO9`、`GPIO21`、`GPIO20`（低有效） | `ESP32GPIO` → `btn_left` / `btn_mid` / `btn_right` | `GPIO9` 复用下载模式；关闭 IDF 主次控制台，UART0 不占用按键 |
| 提示音 | `GPIO6` | `ESP32PWM` → `buzzer_pwm` | 启动先禁用，由 `InputBuzzer` 非阻塞状态机驱动 |
| 计量总线 | `I2C0`：`SCL=4`、`SDA=5`，7 位地址 `0x40` | `ESP32I2C` → `meter_i2c` | 400 kHz、50 ms 超时；INA226 与 INA228 同地址，靠芯片 ID 强校验防错 |
| 显示总线 | `SPI2`：`SCLK=2`、`MOSI=3`、`MISO=-1`；`CS=7`、`DC=1`、`RST=0` | `ESP32SPI` → `lcd_spi`；`ESP32GPIO` → `lcd_cs`/`lcd_dc`/`lcd_rst` | 模式 0、40 MHz（`DIV_2`），收发各 3840 B 双缓冲，单块 1920 B 容纳 4 行。含单字节命令在内的传输均走 DMA，背光硬件常亮 |
| USB 串口 | USB Serial/JTAG | `ESP32CDCJtag` → `usb_cdc` | 独占 USB 外设并接管 `LibXR::STDIO`，IDF 主次控制台均设为 `NONE` |
| 存储与看门狗 | 内部 NVS、片内看门狗、片内温度 | `ESP32NvsFlashDatabase("meter_cfg")` → `database`；`ESP32Watchdog` → `watchdog`；`RamFS` → `ramfs` | 片温明确标注来源（芯片结温），不替代外部功率器件温度 |

### 3.2 工程目录与 XRobot 集成布局

对标 `bsp-dev-mc02` 与 `xrobot-skills`，BSP 布局如下：

```text
CMakeLists.txt                ESP-IDF 顶层工程配置
sdkconfig.defaults            统一 4 MB ESP32-C3 基线（1000 Hz、8 KB 主栈、禁用 IDF 控制台）
partitions.csv                干净 4 MB 分区表（nvs 24 KB + phy_init 4 KB + factory 3 MB）
.clang-format / .gitattributes LibXR/XRobot 格式与 LF 行尾规范
xrobot.lock                   xrobot setup 生成并提交的模块锁文件
Modules/modules.yaml          xrobot: 1.0.1 与 INA226、ST7789、INA228 模块请求
Modules/sources.yaml          官方源 + 项目索引 index.yaml
Modules/index.yaml            独立模块仓库索引（合入官方源后可移除）
Modules/xiaoshuaijie/*/       xrobot setup 检出目录（Git 忽略）
Modules/xrobot-org/INA228/    官方模块检出目录（Git 忽略）
User/app_main.hpp/.cpp        手写 ESP32-C3 BSP 装配、无条件 XR_REGISTER 与唯一 XROBOT_MAIN()
User/xrobot.yaml              默认配置（等价 Normal）
User/Config/normal.yaml       Normal 板型 XRobot 配置（实例化 xiaoshuaijie/INA226）
User/Config/pro.yaml          Pro 板型 XRobot 配置（与 User/Config/pro.defaults 配套）
User/xrobot_main.hpp          xrobot gen 生成（Git 忽略，由 LibXR XRobotFreshness 校验）
main/Kconfig.projbuild        板型选择（POWER_METER_BOARD_NORMAL / POWER_METER_BOARD_PRO）
main/CMakeLists.txt           设置 XROBOT_MODULES_DIR，接入 libxr/cmake/esp32.cmake 与板型交叉校验
main/main.cpp                 极简 ESP-IDF app_main()，转调 PowerSampleAppMain()
main/application/             全量重写的应用层（P1–P4 逐步交付）
remote/                       全新 ESP-IDF + LibXR 遥控器固件（P4）
web/                          PC 端 Web Serial 刷写与开机动画导出工具
```

### 3.3 Normal / Pro 双板型构建与防错机制

`main/CMakeLists.txt` 在配置阶段交叉校验 Kconfig 板型与 `User/xrobot_main.hpp` 顶部的 `// xrobot: config` 来源，不匹配直接报错终止编译，杜绝错版混编：

```powershell
python tools/setup_modules.py

# Normal 版（INA226，2 mΩ）
xrobot gen -c User/Config/normal.yaml
idf.py -B build/normal -D "SDKCONFIG=build/normal/sdkconfig" -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults" build

# Pro 版（官方 INA228，0.5 mΩ）
xrobot gen -c User/Config/pro.yaml
idf.py -B build/pro -D "SDKCONFIG=build/pro/sdkconfig" -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;User/Config/pro.defaults" build
```

## 4　并发模型、计量与安全保护

### 4.1 单核任务优先级与数据所有权

| 任务 | 优先级（`LibXR::Thread::Priority`） | 建议栈 | 独占状态 | 交互约束 |
|---|---|---|---|---|
| `PowerControl` | `REALTIME` | 3072 B | `GPIO10`、状态机、故障锁存、租约、开通代次 | 急停通过原子标志即时唤醒；普通命令走 `AtomicSlotQueue`；严禁在控制路径写 NVS 或刷屏 |
| `Sensor/Monitor` | `HIGH` | 8192 B（主任务） | `meter_i2c`、传感器实例、校准与 `double` 积分 | `XRobotMain()` 驱动所选传感器的 `OnMonitor()`，采样经 Topic 回调和 `SpscRing` 送入 `PowerControl` |
| `InputBuzzer` | `MEDIUM` | 2048 B | 3 个按键 GPIO、`buzzer_pwm` | 10 ms 去抖、上电防卡键检测；中键按下瞬间设急停标志并唤醒 `PowerControl`；非阻塞 PWM 报警音序列 |
| `UIManager` | `LOW` | 4096 B | `ST7789`、`lcd_spi` | 单独调用 `display.Init()`（约 260 ms）；读取 `LatestSnapshot`，可自由丢帧，绝不阻塞控制 |
| `UsbConsole` / `NetService` | `LOW` | 各 4096 B | `usb_cdc`、Wi-Fi、HTTP、ESP-NOW | 回调仅校验与入队，所有阻塞 I/O 与配置保存限于任务上下文 |

### 4.2 传感器参数、统一计量与积分

- **Normal（`INA226`）**：默认 2000 µΩ 分流、`Averaging::AVG_4`、`US_1100` 双通道转换（标称 8.8 ms）、轮询 10 ms、发布 `ina226_data`。
- **Pro（官方 `xrobot-org/INA228`，`775d0c9`）** 的构造参数由 [pro.yaml](../User/Config/pro.yaml) 提供。地址常量 `INA228_ADDRESS` 为 64（0x40），供启动探测和驱动共用。分流电阻为 500 µΩ，`adcrange_div4=false`，最小采样间隔 10 ms，监控循环休眠 2 ms。Topic 名称 `ina228_data` 须与 `PowerMeterApp::BindSensorTopic` 一致。
  - 启动时先运行控制任务，再只读校验厂商 ID 和器件 ID。探测失败时每秒重试，控制任务按原有自检超时规则处理。保留 `auto_init=true`，以便官方构造函数写入配置。若配置写入失败，构造函数会持续重试。运行期间读失败后，驱动继续轮询，没有原定制版的自动重新配置流程。
  - 锁定的上游驱动固定使用 `ADC_CONFIG=0xFB68`。项目通过 [INA228 补丁](../tools/ina228-adc.patch) 将平均次数、转换时间和结温采样开关加入构造参数。当前 Pro 配置保持三通道各 1052 µs、单次采样、开启结温。ESP32 I²C 总线在 BSP 设置 50 ms 超时。
  - 未完成转换、通信异常和溢出都发布 `valid=false`。开通期间控制器收到无效样本会关断并锁存 `SENSOR_OFFLINE`。需在实板验证采样噪声、无效样本频率和掉电恢复。Pro 的轮询率按驱动发布次数统计。
- **统一适配层 `SensorAdapter`**：
  - 统一输出 `MeterSample`（`seq`、`timestamp_ms`、`bus_voltage_v`、`shunt_voltage_v`、`current_a`、`power_w`、`die_temp_c`、`valid`、`source`）。
  - 在适配层集中施加运行时校准（分流微调系数、零点电流偏置、电压增益，均来自 NVS 并拒绝非有限值或零值），功率统一取带符号 `bus_voltage_v * current_a`。
  - **高精度累计**：使用双精度 `double` 按相邻有效样本梯形均值 × `Δt_ms / 3600.0` 累计 `mAh` 与 `mWh`，消除长时运行时的 `float` 精度吞噬；首样本、数据超时断档或切换校准后重建积分基线。
  - 实时曲线维护时间窗口环形缓冲，降采样保留区间 `(min, max)` 极值，避免漏掉尖峰电流。

### 4.3 安全状态机与保护

- **遥控急停**需先松开，收到新的正常心跳并在本机确认后才能清除。清除后保持关闭。便携遥控器的开通重试只查询回执，首次开通帧丢失需要再次按键。详见[代码审查与回归记录](xrobot-review.md)。

- **状态集合**：`BOOT_SELF_TEST` → `OFF` ↔ `ON`，任意状态发生保护故障立即进入 `FAULT_LATCHED`。
- **无条件关断与防重放**：所有关断入口立即置位原子急停标志并唤醒 `PowerControl`；每次关断递增开通代次（`enable_epoch`），队列中尚未执行的旧开通请求自动作废。
- **禁止自动开通**：上电、看门狗复位、故障解除、网络重连、心跳到达、松开遥控键均不能自动开通负载。
- **首版保护项**：过流、过压、欠压、超温（区分片温与外部传感器）、传感器掉线/样本过期、遥控租约超时。每种故障记录触发原因、时间戳、峰值与恢复条件；静音仅静音蜂鸣器，不解除 `FAULT_LATCHED`。

## 5　高效用户界面与开机动画

- **16 行 Strip Buffer 渲染引擎**使用 7680 B 画布，按条带调用 `ST7789::WriteRect()`。2026-12-16 的 Pro 实板测试中，默认 DMA 阈值 3 会使屏幕停留在旧画面，即使软件报告帧写入成功。仅将阈值改为 0 后，操作者确认彩条及 FPS 可见。保留全 DMA 并把单块扩到 1920 B 后，调试构建测得彩条约 31 FPS，主页约 25 FPS，波形页约 16 FPS。普通页面尚未达到 30 FPS 目标。
- **USB 屏幕诊断**可用 `bench status` 只读查询运行时间、模式（0 开机、1 普通、2 彩条）、页号（0–4）、完整帧数、失败次数、最后错误和条带纵坐标（−1 表示非条带操作或未报错）、复位原因（ESP-IDF 的 `esp_reset_reason_t`）、左右短按计数及两个任务的最小剩余栈字节数。`bench on` 和 `bench off` 进入和退出彩条页，普通模式下 `bench prev` 和 `bench next` 可绕过按键模拟翻页。屏幕无 MISO，软件写完不代表面板实际显示，验收还需目视确认。
- **开机动画**：由 [Power Sample Studio](../web/README.md) 导出 `boot_logo.hpp`，在 `UIManager` 完成 `ST7789::Init()` 后逐行渲染，按键可随时跳过，发生故障或关断事件优先中断。
- **页面与交互**：
  - 5 个页面：实时主屏（电压/电流/功率/输出状态/数据年龄/故障旗标）、电量与运行时间、实时极值曲线、保护阈值与本机设置、网络与设备信息。
  - 按键：左右短按翻页、中键按下即刻关断、中键长按 1 s 发起开通、左键长按 1 s 旋屏（`DEG_90` ↔ `DEG_270`）、上电按住的键须先松开才生效；故障解除采用独立确认手势，不与开通合并。

## 6　新通信、遥控与存储

- **持久化设置（`SettingsStore`）**：直接基于 `LibXR::ESP32NvsFlashDatabase("meter_cfg")`，保存带 `schema_version`、`board_variant` 与 CRC32 的结构体，依托 NVS 原生页校验与 `nvs_commit` 原子提交；版本不符、板型不符或损坏时回退安全默认值并保持输出关闭。默认不记忆开通状态，配置写入限频。
- **USB 串口（`UsbConsole`）**：独占 `ESP32CDCJtag`，同时支持人类友好的交互命令（`help` / `status` / `on` / `off` / `cal` / `cfg` / `stream`）与带版本和 `request_id` 的逐行 JSON 协议，限行长与发送速率，刷写前自动释放。
- **设备网页（`NetService`）**：首次启动关闭 Wi-Fi，之后恢复上次保存的开关和 AP/STA 模式。关闭时保留模式与凭据，开关、模式或凭据变更立即写入 NVS。INFO 页长按右键 1 秒切换 Wi-Fi，故障锁存时优先执行故障确认。内嵌 `gzip` 压缩单页应用，提供统一 REST API v1：`GET /api/v1/status`、`PUT /api/v1/output`（`enabled: true/false` + `request_id`）、`POST /api/v1/fault/clear`、`GET/PUT /api/v1/settings`、`POST /api/v1/calibrate`。区分 `400` / `403` / `409`（故障锁定） / `503` 错误码，读写权限分离。
- **ESP-NOW v1 与新遥控器（`remote/`）**：定宽打包结构体（带 `static_assert(sizeof(...))`、魔数、协议版本、消息类型、会话 ID、递增序号、载荷与校验），本机确认配对后采用加密单播。便携按键版按需唤醒并显示主机回执；常在线急停版持续心跳续期租约，按下急停立即关断，释放保持关闭，租约超时自动关断并锁存。

## 7　USB 固件打包与刷写（`web/`）

- 统一针对 4 MB 分区布局（`nvs 0x9000/0x6000`、`phy_init 0xf000/0x1000`、`factory 0x10000/0x300000`），彻底移除旧 2 MB 与历史兼容表分支。
- [`tools/pack-firmware.mjs`](../tools/pack-firmware.mjs) 从 `flasher_args.json` 校验芯片、引导、分区与应用描述符后生成 `.pmfw`；浏览器端先检测再确认写入，相同引导与分区表仅更新 `factory`，空白分区表或引导变更则三段写入，遇未知或旧版分区直接中止并提示备份。

## 8　分阶段实施顺序与验收标准（P0–P5）

验收分级严格对齐 [testing-and-acceptance.md](https://github.com/xrobot-org/xrobot-skills/blob/c0c2b0d00704f2f9bad4b23bc7fdc19cedce827b/skills/xrobot-contrib/references/testing-and-acceptance.md)（L1 静态/编译、L2 主机确定性回归、L3 Sanitizer、L6 目标交叉编译、L7 实板验收、L8 发布验收）：

| 阶段 | 交付内容 | 完成证据 |
|---|---|---|
| **P0 模块标准化与 BSP 基线** | 发布官方规范版 `xiaoshuaijie/INA226`、`xiaoshuaijie/ST7789`（`dev`/`master` + Module CI）；接入官方 `xrobot-org/INA228`；建立标准 `Modules/`、`User/`、4 MB `sdkconfig.defaults` / `partitions.csv` 与板型交叉校验；同步更新 `docs/` 与 `web/` | L1/L2/L3：`xrobot module show`、`clang-format`、WSL ASan/UBSan 单元测试全过，Module CI 绿灯；L6：`python tools/setup_modules.py` + Normal/Pro 双板型 ESP32-C3 编译通过且错版拦截生效 |
| **P1 硬件实装与外设基准** | 实板跑通 `User/app_main.cpp`、验证 GPIO10 上电电平、实现 `SensorAdapter` 与 `ST7789` 彩条/四角/帧率测试 | L7：记录两板型 ID 校验、零点/正反向误差、拔插重连、ST7789 四向偏移与 40 MHz DMA 耗时 |
| **P2 本机安全闭环** | 实现 `PowerControl`、`SettingsStore`、`InputBuzzer`、`double` 积分与 `ESP32Watchdog` | L2 状态机/保护/积分主机测试 + L7 实板急停时延（1/10/50/299 ms）、卡键与断电恢复测试 |
| **P3 高效 UI 与开机动画** | 实现 16 行 Strip Buffer 渲染、5 页面、极值曲线、旋屏与 `MeterSplash` 集成 | L6/L7：30+ FPS 无闪烁、动画/旋屏期间急停时延不劣化、长跑内存平稳 |
| **P4 新协议、网络与遥控器** | 实现 `UsbConsole`、`NetService`（HTTP v1 + ESP-NOW v1）及 `remote/` 两款新遥控器 | L2 协议编解码/重放回归 + L7 丢包、乱序、切信道、租约超时与多入口并发测试 |
| **P5 发布与官方索引提交** | 两个模块提交 XRobot 官方索引、ESP32-C3 CI、Normal/Pro 正式 `.pmfw` 签名与 `web` HTTPS 部署 | L8：空片/升级刷写、错版拦截、拔线恢复与实机全功能验收通过 |
