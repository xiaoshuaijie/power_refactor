# Power Sample 的 XRobot 代码审查

审查基于 `b58a64a` 及当前工作区，包含官方 INA228 迁移。依据为 [模块与锁文件](../xrobot-skills/skills/xrobot/references/modules.md)、[模块开发](../xrobot-skills/skills/xrobot-contrib/references/module-development.md)、[并发与错误处理](../xrobot-skills/skills/xrobot-contrib/references/coding-conventions.md) 和 [验收分级](../xrobot-skills/skills/xrobot-contrib/references/testing-and-acceptance.md)。急停和租约的具体行为依据项目自身的[控制要求](libxr-migration.md#43-安全状态机与保护)和协议字段。

## 七项发现与修复

修复前，在主机按实际启动路径提交租约配置后，没有心跳也能开通。远端急停关闭了输出，随后没有松开或确认就能重新开通。补入回归用例后，旧实现有 14 个控制断言和 1 个蜂鸣器断言失败。下表记录修复后的行为。

| 原问题 | 现在的处理 | 验证入口 |
|---|---|---|
| 高 · 配置被当作心跳 | [租约配置](../main/application/power_control.cpp#L191) 不再续期，切换配对或租约模式会使旧心跳失效。仅以有效心跳的接收时间计算剩余时长，已过期的排队心跳无效。 | [启动和重复配置](../test/host/test_power_control.cpp#L468)、[更换配对](../test/host/test_power_control.cpp#L630) |
| 高 · 远端急停未锁存 | [接收回调](../main/application/comms/net_service.cpp#L1031) 同时识别急停帧与心跳中的按下状态。[独立急停标志](../main/application/power_control.cpp#L200) 不依赖普通队列容量。若已有保护故障，保留其记录，同时要求急停释放。普通 OFF 只关断。 | [满队列急停](../test/host/test_power_control.cpp#L468)、[故障重叠和本机确认](../test/host/test_power_control.cpp#L591) |
| 高 · 单核抢占导致读者自旋 | [多读者快照](../main/application/app_types.hpp#L723) 改为两个原子字缓冲区，写完整后才切换版本。写者被抢占时可读取上一版。每个快照多占一份载荷的空间。设置访问使用互斥锁，校准更新在锁内串行发布，由采样任务独占消费 LibXR 的 LatestSnapshot。 | [两个并发读者、两万次发布](../test/host/test_app_types.cpp#L139) |
| 高 · 设置更新部分失败仍返回成功 | [设置提交](../main/application/power_meter_app.cpp#L474) 将保护阈值、权限、租约和静音合成一条命令。控制任务确认成功后才发布配置并安排存储。队列满或排队超时不修改配置。即时存储失败返回 REJECTED_STORAGE_ERR，运行值仍生效并保留待写状态。 | [队列满、参数非法和完整应用](../test/host/test_power_control.cpp#L630) |
| 中 · 迟到回执串扰 | [同步提交](../main/application/power_meter_app.cpp#L412) 使用[槽位状态](../main/application/power_control.hpp#L53)决定取消和执行谁先成功。200 ms 是排队等待期限。取消成功由消费者丢弃并回收槽位，不发回执。已开始执行则等待本次完成后再复用槽位。关断信号不受取消影响。 | [取消后复用](../test/host/test_power_control.cpp#L531)、[取消与接单竞争](../test/host/test_power_control.cpp#L557) |
| 中 · 多任务操作蜂鸣器 | [静音请求](../main/application/input_buzzer.cpp#L33) 只发布意图，PWM 状态由按键任务在下一次 Tick 处理，任务标称间隔 10 ms。 | [播放中静音、取消静音](../test/host/test_settings_input.cpp#L310) |
| 中 · 重试重复开通 | [遥控端](../remote/main/remote_app.cpp#L495) 一次按键只发一次 ON，后续使用相同请求 ID 和新的传输序号查询。[主机](../main/application/comms/net_service.cpp#L908) 按会话和请求 ID 缓存最近一次开通结果，并返回实时输出状态。缺失记录时拒绝执行。遥控器检查来源、会话、请求 ID 和回执序号。 | [重试动作和迟到回执](../test/host/test_espnow_protocol.cpp#L294) |

## 操作变化

- 常在线急停按下后，需要松开并收到更新的正常心跳，再在本机确认清除故障，最后重新发出开通指令。心跳、松开和确认均不会自行开通。
- 主机与便携遥控器需要配套更新。旧遥控器每次重试都会生成全新的开通请求，主机无法区分它和新按键。新版首个 ON 帧丢失时需重新按键，OFF 保留重发。
- 两个板型共用生成入口。切换板型需先选择对应的 YAML，构建步骤见[工程说明](libxr-migration.md#33-normal--pro-双板型构建与防错机制)。

## 模块与验证结果

- LibXR `v2.0.1`、XRobot `1.0.1`、CodeGenerator `6.0.1` 与技能基线一致。已通过 `xrobot setup --frozen --offline`、`xrobot format --check` 和生成头摘要校验。原先 INA226 与 ST7789 的检出提交偏离锁文件，现已按原锁恢复。官方 INA228 锁在 `775d0c9`，三个检出目录均无本地修改。
- Pro 使用 [配置文件](../User/Config/pro.yaml) 和 [只读启动探测](../main/application/ina228_probe.hpp)。[官方模块差异](libxr-migration.md#42-传感器参数统一计量与积分) 包括固定无平均、配置写入失败持续重试、未就绪发布无效样本、读失败后不自动重配。原定制版的功能覆盖不能沿用。
- **L2/L3**　WSL 上启用 ASan 和 UBSan，主机 8 组测试通过。快照和控制两组额外各重复 10 轮，包含每轮 5000 次取消与执行竞争。主机测试覆盖状态机、同步槽位、协议和蜂鸣器等逻辑，不模拟完整 Wi-Fi 与 FreeRTOS 调度。
- **L6**　ESP-IDF v5.5.2 的 ESP32-C3 目标验证范围包括 Normal、Pro、便携遥控和常在线急停。构建使用各自的 sdkconfig。
- **尚未完成 L7**　未烧录、未测量 GPIO、ADC 噪声、掉电重连、实际急停时延或 RTOS 抢占。实板验收前，不能据此认定适合带载使用。
