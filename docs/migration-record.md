# Power Sample 重写工作记录

## 1　当前基线与任务约定

- **架构基线**：ESP32-C3（单核，FreeRTOS 1000 Hz，4 MB Flash）、ESP-IDF v5.5.2、LibXR v2.0.1（`5161373d`）、XRobot 1.0.1。
- **重写原则**：完全不兼容旧项目（[wireless-switching-power-meter](file:///E:/RM/libxr_exe/old/wireless-switching-power-meter) 仅作硬件与需求参考），全部按 [xrobot-skills](../xrobot-skills) 官方规范重写。
- **模块分发策略**：
  - `xiaoshuaijie/INA226`：独立 GitHub 仓库（Apache-2.0，`dev`/`master` 双分支），准备作为 XRobot 官方子项目。
  - `xiaoshuaijie/ST7789`：独立 GitHub 仓库（Apache-2.0，`dev`/`master` 双分支），准备作为 XRobot 官方子项目。
  - `xrobot-org/INA228`：XRobot 从官方索引检出 `775d0c9` 到 `Modules/xrobot-org/INA228`，Pro 参数在 `User/Config/pro.yaml`。

### Pro 版迁移至官方模块

Pro 与 Normal 共用生成的监控循环。BSP 在首次构造 INA228 前检查器件 ID，应用层继续按校准后的电压和电流计算功率。参数边界、初始化和异常语义见[传感器配置](libxr-migration.md#42-传感器参数统一计量与积分)。主机测试改为 `test/host/test_ina228.cpp`。

下文第 2、3 节保留迁移前记录。原定制驱动的测试、固件大小、摘要和打包结果仅对应旧版，不能用于验收官方模块版本。

## 2　架构审查与关键决策记录（迁移前）

1. **废弃临时 `ModulePackages/` 与 `config/` 拼接方式**：旧基线在 `main/CMakeLists.txt` 中手动 `add_subdirectory("../ModulePackages/...")`，未按 `xrobot-skills` 使用 `XROBOT_MODULES_DIR`、`Modules/`、`User/` 与 `xrobot.lock`。现已全面迁移至标准 XRobot BSP 目录结构，并删除旧的临时目录。
2. **修复 `xrobot-org/INA228` 7 项短板改为本地专用模块**：原规划直接锁定上游 `xrobot-org/INA228` 并在应用层绕行其硬编码采样、无器件 ID 校验、无限 I²C 阻塞和 `EMPTY`/错误混同等缺陷。现按最终决策改为 `LocalModules/INA228/` 本地定制，在驱动层根治全部 7 项问题。
3. **修复 `XRobotMain()` 作用域与 `xrobot.lock` 约束冲突**：原规划拟将本地业务 `PowerMeterApp` 放入 `User/*.yaml` 末尾以获取前面静态实例引用，但 `xrobot 1.0.1` 仅允许实例化 `xrobot.lock` 中的 Git 模块。现明确：Normal 版通过 `User/Config/normal.yaml` 实例化 `xiaoshuaijie/INA226` 并经 Topic 解耦；Pro 版通过 `LocalModules/INA228` 发布同构 Topic；`ST7789` 由 `Modules/xiaoshuaijie/ST7789/` 提供头文件并在 `User/app_main.cpp` 构造后独占注入 UI 任务（不引入全局单例污染官方驱动）。
4. **统一 4 MB 干净分区与板型防错校验**：取消 2 MB 默认 / 4 MB 覆盖分裂，移除针对旧 Arduino `huge_app.csv` 的 `0xE000–0xFFFF` 预留，统一采用 `partitions.csv`（`nvs 24 KB`、`phy_init 4 KB`、`factory 3 MB`）与 `sdkconfig.defaults`（含 `CONFIG_ESP_CONSOLE_NONE=y` 与 8 KB 主栈）；通过 `main/Kconfig.projbuild` + `main/CMakeLists.txt` 交叉校验 Kconfig 板型与 `User/xrobot_main.hpp` 配置，不匹配直接报错阻断构建。
5. **模块代码与文档全面对齐官方规范**：`INA226` 与 `ST7789` 重写为单头文件、强类型枚举（`Averaging`/`ConversionTime`/`Rotation`）、可选指针依赖（`ST7789` 的 `rst`/`bl`）、完整双语 Doxygen、`MODULE_<NAME>_SRC` CMake、标准双语分段 README、Apache-2.0 LICENSE 与含主机测试的 GitHub Actions CI。
6. **远端仓库命名纠偏**：原 `https://github.com/xiaoshuaijie/INA266.git` 与 TI 芯片型号及 XRobot 强约束（仓库名 = 头文件名 = 类名）冲突，已更正为 `xiaoshuaijie/INA226` 并同步更新 `Modules/index.yaml` 与 `xrobot.lock`。
7. **修复模块 CI 在 `RelWithDebInfo` 下的 `-DNDEBUG` 缺陷**：本地按 `.github/workflows/build.yml` 复现发现 `RelWithDebInfo` 默认注入 `-DNDEBUG`，导致 `assert(...)` 被裁剪并触发 `-Wall -Wextra -Werror` 的 unused 报错；已在 `INA226`（`8a5469b`）与 `ST7789`（`f9e0410`）同步对齐 `module-ci.yml@v1` 的 `-O2 -g` 编译选项，并将测试断言改为恒生效的 `CHECK(...)` 宏。
8. **ESP32-C3 栈安全优化（`WaveformSnapshot` / `LatestSnapshot`）**：将 `LatestSnapshot<T>::Store`/`Load` 改为逐字原子流式读写（栈开销由 `sizeof(T)` 降至 4 B），并将 `IAppFacade::GetWaveformSnapshot(WaveformSnapshot& out)` 改为出参模式，确保 4096 B 任务栈安全。

## 3　交付状态与验证证据账本

按 `xrobot-contrib` 的交付状态与 L1–L8 证据分级持续记录：

| 对象 / 路径 | 交付状态 | 证据级别与结果 | 边界与待办 |
|---|---|---|---|
| `xiaoshuaijie/INA226` | 已重写、修复 CI 并推送 `master`/`dev`（`8a5469b2431dc2e30e2547b613dc5426d6a0e468`） | **L1/L2/L3**：`xrobot check-module` 构造探针 + WSL `g++ 13.3` C++20 `-Wall -Wextra -Werror` 主机测试（`ina226_test`）全过；`clang-format` + LF 合规 | GitHub Actions 远端当前显示 0 runs / "No workflows found"（见 §4 诊断）；待仓主开启 Actions 确认绿灯，并做 L7 Normal 实板采样验收 |
| `xiaoshuaijie/ST7789` | 已重写、修复 CI 并推送 `master`/`dev`（`f9e0410c76cbac2a7fcef911e00308611aa45572`） | **L1/L2/L3**：`xrobot check-module` 构造探针 + WSL `g++ 13.3` C++20 `-Wall -Wextra -Werror` 主机测试（`st7789_test`）全过；`clang-format` + LF 合规 | GitHub Actions 远端同上显示 0 runs（见 §4 诊断）；待仓主开启 Actions 确认绿灯，并做 L7 实板彩条/帧率/旋转验收 |
| `LocalModules/INA228` | 已完成本地定制并纳入主工程跟踪 | **L1/L2/L3**：WSL `test_ina228_local`（LibXR Linux 后端 + ASan/UBSan）PASS；已编入 Pro 目标固件 | 仅本地使用，不上传独立远端；待 L7 Pro 实板精度与芯片温度验收 |
| `power_sample` P0（`Modules/`、`xrobot.lock`、`User/`） | 已清洁重拉并锁定正式 GitHub 仓库 | **L1/L6**：`xrobot setup --update --context-ref refs/heads/master`、`xrobot format --check`、`xrobot setup --frozen --context-ref refs/heads/master`、`xrobot gen -c User/Config/normal.yaml` 全部退出 0；`xrobot.lock` 锁定 `INA226@8a5469b` 与 `ST7789@f9e0410` | `User/xrobot_main.hpp` 保持 Normal 基线（`digest 0aca2df7...`） |
| P1–P2 核心安全与数据引擎（`main/application/app_types.hpp`、`sensor_adapter.*`、`power_control.*`、`input_buzzer.*`、`settings_store.*`、`power_meter_app.*`、`User/app_main.cpp`） | 已完成实现与全量 BSP 集成 | **L1/L2/L3**：WSL `g++ 13.3` `-Wall -Wextra -Werror -fsanitize=address,undefined` 全过 — `test_app_types`（3/3，66 checks）、`test_sensor_adapter`（5/5，313 checks，含 360k 步 `double` 梯形积分与 min/max 波形）、`test_power_control`（4/4，152 checks，含无条件急停/`enable_epoch`/全保护锁存/零自动上电）、`test_settings_input`（3/3，68 checks）；架构不变量审计 PASS（GPIO10 首行拉低、REALTIME 零阻塞/零 NVS/零堆分配、`ESP32Watchdog` 喂狗） | 待 L7 实板带载急停延迟、OCP/OVP/UVP/OTP 实测、NVS 掉电持久化与看门狗恢复验收 |
| P3 高效 Strip-Buffer UI（`main/application/ui/font_data.hpp`、`boot_logo.hpp`、`strip_canvas.*`、`ui_manager.*`） | 已完成 16 行条带渲染引擎、可打断开机动画与 5 页 UI + 诊断彩条页 | **L1/L2/L3**：`test_strip_canvas`（4/4，50 checks，7,680 B 静态大端 RGB565 缓冲、越界裁剪、16 行与 1 行逐像素一致、min/max 峰值保留）ASan/UBSan PASS；渲染主循环零堆分配 | 待 L7 实板视觉/FPS（≥ 30 FPS）/开机动画按键急停打断/`DEG_90`↔`DEG_270` 旋转验收 |
| P4 通信与遥控（`main/application/comms/espnow_protocol.hpp`、`web_assets.hpp`、`usb_console.*`、`net_service.*` 与独立工程 `remote/`） | 已完成 USB CLI/JSON-line 控制台、默认离线 Wi-Fi/HTTP REST v1/Gzip SPA（3,618 B）、ESP-NOW v1 协议及双模式遥控器固件 | **L1/L2/L3/L6**：`test_espnow_protocol`（4/4，155 checks）与 `test_usb_console`（3/3，70 checks）ASan/UBSan PASS；`remote/` ESP-IDF v5.5.2 双模式零警告编过 — Portable（`0xbd500` B，75% free）、Always-On E-Stop（`0xbb390` B，76% free） | 待 L7 实板 USB CDC 命令行/JSON 流、Wi-Fi AP/STA + REST v1 + SPA 联调、双板 ESP-NOW 配对/急停/租约超时验收 |
| `power_sample` 整机验证与打包（`test/host/`、ESP-IDF v5.5.2、`.pmfw`） | P1–P4 整机集成验证全部通过 | **L1/L2/L3/L6**：37/37 `.hpp`/`.cpp` 文件 `clang-format --dry-run --Werror` + LF 零问题、`git diff --check` 通过；WSL Host `ctest` **8/8 套件全过**（6.24 s，0 警告 / 0 ASan/UBSan 错误）；Normal 编译通过（`0xef560` B，69% free，bootloader `0x5250` B，`.pmfw` SHA-256 `ec4c18e43862326623eeee3117641f43b931a07126cd1f6ad4dd8721e3de7222`）；Pro 编译通过（`0xef870` B，69% free，bootloader `0x5250` B，`.pmfw` SHA-256 `21b8931aaf82297afe0421f9a38ca554df2e553ec6fec3ca86230589d1476613`）；错版负向测试（`normal.yaml` + `pro.defaults`）被 CMake 明确拦截（`exit=2`） | 待 L7 实板全量上电与带载回归 |
| 旧版独立刷机工具（P1–P4 历史记录） | 当时已适配统一 4 MB 分区布局，现已并入 Studio（见 §5） | **L2** 旧版测试 **5/5 PASS**，已用 P1–P4 真实 Normal/Pro 编译产物完成 `.pmfw` 打包与 SHA-256 校验 | 新版四目标 Web Serial 实板刷写仍待 L7 验收 |

## 4　后续待办（远端 CI 设置与 L7 实板验收）

### 4.1　GitHub Actions 远端诊断（需仓主确认）

- 现状：`https://github.com/xiaoshuaijie/INA226/actions`（`8a5469b`）与 `https://github.com/xiaoshuaijie/ST7789/actions`（`f9e0410`）均返回 **0 workflow runs / "No workflows found"**（`/actions/workflows/build.yml` 返回 404，对应 commit `/checks` 无记录）。
- 已排除项：两仓库的 `.github/workflows/build.yml` 均为合法 LF YAML 且已在线上 `master`/`dev` 可见（raw HTTP 200），上游 `xrobot-org/XRobot/.github/workflows/module-ci.yml@v1` 可达（HTTP 200），GitHub Actions 服务状态正常，且本地 WSL 已完整复现 `xrobot check-module` + `host-test` 通过。
- 诊断结论：同账号下含 `.github/workflows/*.yml` 的其他仓库（如 `XRDAP-ESP`、`ST-Forge`）同样为 0 runs（仅 `jie-modules` 有 GitHub Pages 内置运行记录），且两新建仓库默认分支 symref 当前为 `refs/heads/dev`。请仓主在 GitHub **Account / Repository Settings -> Actions -> General** 核查并启用 Actions（同时可按需将默认分支切换为 `master`），再通过一次 `workflow_dispatch` 或空提交触发并确认 `Module CI` 绿灯。

### 4.2　L7 实板硬件验收清单

1. **上电与急停安全**：验证 GPIO10 上电全程低电平（示波器无毛刺）、开机卡键保护生效、开机动画期间按中键/发急停立即切断、任意 `ON` 时刻 1 ms–300 ms 内急停无条件断开、故障锁存必须人工解除且不会自动上电。
2. **Normal / Pro 计量与保护**：核验 INA226（Normal）与 INA228（Pro，含芯片温度）电压/电流/功率/mAh/mWh 实测精度、I²C 拔线故障与重连恢复、OCP/OVP/UVP/OTP 阈值触发及蜂鸣器非阻塞提示。
3. **ST7789 显示与交互**：验证实板开机动画、5 页切换、长按左键 `DEG_90`↔`DEG_270` 旋转持久化、诊断彩条/边框对齐与实测帧率（目标 ≥ 30 FPS）。
4. **USB / Wi-Fi / Web / ESP-NOW / Studio**　验证 USB CDC/JTAG CLI 与 JSON-line 协议、手动开启 Wi-Fi 后的 REST v1 与板载页、AP/STA 在线切换、ESP32-C3 遥控器配对与解除、急停与租约断链保护，以及 Studio 通过 Web Serial 实板刷写四个目标。

## 5　Power Sample Studio 网页工作台与 4 目标发布体系升级（WP1–WP6）

- **固件通信**　USB JSON-line（命令上限 384 B）与 HTTP REST v1 对齐遥测、输出和保护、校准、Wi-Fi 凭据与在线切换、ESP-NOW 配对与解除、ST7789 结构化诊断和屏幕控制。修复切换 Wi-Fi 时连接提前断开的问题，HTTP 成功回包后延迟 150 ms 重配网络。
- **缓冲区与配对状态**　密码只写，响应仅指示是否已设置。配置解析后清零请求暂存区。JSON 字符串转义使用固定缓冲区，无堆分配。HTTP 响应复用 `NetService::http_json_scratch_`，减轻 4 KB `httpd` 栈压力。解除配对后，`SyncPairedPeerFromSettings` 删除旧 peer，清除 MAC、LMK、会话、链路、重放窗口及快速路径镜像。
- **工作台与板载页**　[Studio](../web/README.md) 扩展到运行总览、波形监控、输出与保护、无线与遥控、校准与诊断、固件与开机动画、连接与外观七个视图。HTTP 波形接入 `/api/v1/waveform` 的 120 桶硬件极值包络。[生成器](../tools/gen_web_assets.py) 将离线板载页写入 [web_assets.hpp](../main/application/comms/web_assets.hpp)，HTML 原文 **13,079 B**，gzip **5,719 B**（上限 8,192 B）。`python tools/gen_web_assets.py --check` 可核对生成结果。
- **打包与发布**　移除旧 `web-flash/`，改用 XRDAP-ESP 风格的 `web/boards.json`、`tools/pack-firmware.mjs` 与 `tools/assemble-pages.mjs`。推送 `v*` 标签后，`.github/workflows/build.yml` 执行格式检查、主机与 Web 测试、Normal / Pro / Portable / E-Stop 四目标 ESP-IDF 构建，发布含固件包、合并镜像和 `SHA256SUMS` 的 GitHub Release。成功后自动触发 `.github/workflows/deploy-pages.yml`，将 Studio 与同源刷机目录发布到 GitHub Pages。
