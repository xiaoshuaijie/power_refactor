# Power Sample · 无线开关功率计

Power Sample 是一套基于 **ESP32-C3** 的功率计固件和网页工作台。板上屏幕显示电压、电流、功率和累计电量，电脑可通过 USB 或 Wi-Fi 查看波形、配置保护和校准传感器。另有两种 ESP-NOW 遥控器固件。

[工作台使用手册](web/README.md) · [遥控器说明](remote/README.md) · [固件下载](https://github.com/xiaoshuaijie/power_refactor/releases) · [构建记录](https://github.com/xiaoshuaijie/power_refactor/actions/workflows/build.yml)

**v1.1.0** 新增 [IO10 输出诊断](#io10-输出诊断)。Studio 还将监控与烧录连接分开，支持升级前对比分区、备份完整 Flash，以及在分区一致时保留设置升级。

![Power Sample Studio 离线演示中，四条波形分别显示电压、电流、功率和芯片结温](docs/images/studio-scope.png)

*上图为工作台的离线演示。数据来自模拟的 6S 电池与无刷电机。*

## 本次监测与手机查看

在板载页或 Studio 的「运行总览 → 本次监测」输入功率、电压、电流上限，点击「开始计数」。上限留空的通道只记峰值。点击各通道的超限次数，再点事件编号，可查看起止时间、持续时长、超限点数、峰值和超出量。

刷新或断开后，网页可显示最近同步的离线副本。重新连接同一设备后，网页会补齐本轮记录。停止计数并等同步完成后，点击「导出三通道 CSV」可一次保存全部事件。每个通道最多 13,430 次，任一通道存满后整轮停止。开始新一轮或清空会替换本轮记录。详见[使用说明与验收记录](docs/monitoring.md)。

「波形监控」中的「手动 A/B 测量」支持按秒输入起止时间。横轴显示时长仅影响当前视图。

## 选择固件

先核对 PCB 上的传感器型号和分流电阻。普通版和 Pro 版都使用 ESP32-C3、4 MB Flash 和 240 × 135 的 ST7789 屏幕，仅凭 USB 串口名称无法区分板型。

| 目标 | 硬件或用途 | Studio 固件包 |
| --- | --- | --- |
| 普通版 | INA226，2 mΩ | `power-sample-normal.pmfw` |
| Pro 版 | INA228，0.5 mΩ，支持芯片结温 | `power-sample-pro.pmfw` |
| 便携遥控器 | 按键唤醒，空闲时深度休眠 | `power-meter-remote-portable.pmfw` |
| 常在线急停遥控器 | 持续发送心跳，配合主机租约控制 | `power-meter-remote-estop.pmfw` |

正式版本发布后，可从 [Releases](https://github.com/xiaoshuaijie/power_refactor/releases) 下载对应的 `.pmfw`。需要指定提交的固件时，在 [Build & Release](https://github.com/xiaoshuaijie/power_refactor/actions/workflows/build.yml) 中打开成功的构建，下载并解压对应的 `firmware-*` 产物。也可按下文从源码构建。

## 启动工作台

仓库已包含编译好的网页。克隆后在仓库根目录运行以下命令，只查看网页时无需安装 ESP-IDF。

```sh
git clone --recurse-submodules https://github.com/xiaoshuaijie/power_refactor.git
cd power_refactor
python -m http.server 8175 --bind 127.0.0.1 --directory web/public
```

使用桌面版 Chrome 或 Edge 打开 [本地 Studio](http://127.0.0.1:8175/)，按需选择连接方式。

| 想做什么 | 操作 |
| --- | --- |
| 没有硬件，先看效果 | 顶栏选择「离线演示」并连接，按 `2` 查看四通道波形。演示不会读写实物。 |
| 连接功率计 | 用 USB 数据线连接板子，关闭占用串口的监视器，选择「USB 串口 → 连接监控」，授权对应端口。 |
| 排查显示 ON 但负载无输出 | 按 `5` 进入「校准与诊断」，查看 [IO10 控制指令与实际电平](#io10-输出诊断)。 |
| 从 USB 切到 Wi-Fi | 电脑接入板子所在网络，等本地 Studio 自动填入设备 IP，点击「切换到 Wi-Fi」。详见 [Wi-Fi 与板上按键](#wi-fi-与板上按键)。 |
| 导出或回放数据 | 在「波形监控」设置触发和 A/B 游标，导出 CSV、会话 JSON 或 PNG。CSV 和 JSON 可再次载入。 |
| 用手机查看读数 | 连接板子热点或同一局域网，在手机浏览器打开 `http://<板子 IP>/`。板载页无需电脑提供服务。 |

### 首次烧录与升级

1. 关断输出并**断开负载**，保持 USB 供电稳定。按 `6` 打开「固件与开机动画」，点击「连接烧录串口」。网页会读取设备分区表。
2. 点击「备份完整 Flash」，确认已保存 4 MiB 的 `.bin` 文件。选择对应板型，载入本地 `.pmfw` 或拉取在线固件，对比新旧分区。
3. 同一板型、分区表一致时选择「正常升级」，保留设置、配对和监测历史。空板或旧分区迁移时选择「首次安装」。核对写入计划后确认，首次安装会**擦除整片 Flash** 再烧录。
4. 校验完成并复位后，点击顶栏「连接监控」，在「运行总览」检查板型、采样和故障状态。上电后负载输出保持关闭。

自动连接失败时，按住功率计左键（BOOT / GPIO9），短按并松开 RESET，再松开 BOOT。勾选「已手动进入下载模式」后重新连接烧录串口。详见[刷机说明](web/README.md#固件打包发布与-github-pages)。

## IO10 输出诊断

将功率计固件和 Studio 一起升级到 v1.1.0 或更高版本。通过 USB 或 Wi-Fi 连接后，按 `5` 打开「校准与诊断 → IO10 与系统诊断」。Studio 约每秒回读一次，也可点「立即刷新」。手机打开板载网页后，在「系统诊断」查看同一组数据，约每两秒刷新一次。

| 控制指令 | IO10 实际电平 | 如何判断 |
| --- | --- | --- |
| OFF | LOW | 使能脚已拉低。 |
| ON | HIGH | 使能脚已拉高。若负载仍无输出，需另行检查供电、开关驱动和负载端电压。 |
| ON | LOW | 指令与电平不一致。先关断输出，确认断电后再检查接线和驱动电路。 |
| OFF | HIGH | 使能脚仍为高电平。请断开主电源，确认断电后再排查。 |
| 任意 | 不可用 | 等下一次刷新。若持续显示「固件未提供」，请核对固件版本。离线演示没有实物回读。 |

![模拟异常示例，控制指令为 ON，引脚回读为 LOW，Studio 标出不一致](docs/images/io10-diagnostics.png)

*上图为模拟异常。Pro 版（INA228）实板在断开负载后通过 USB 开通约 0.5 秒。开通前读到 OFF / LOW，开通期间连续三次读到 ON / HIGH，关断后恢复 OFF / LOW。*

**回读只反映采样时刻的引脚数字电平。** 它无法确认负载端电压，也无法捕获两次采样之间的短脉冲。查看诊断不会改变输出状态。详见[协议字段和刷新行为](web/README.md#io10-输出回读)。

## Wi-Fi 与板上按键

**首次启动默认关闭 Wi-Fi。** 从主屏短按一次左键进入第 5 页 `INFO`，长按右键 1 秒切换 Wi-Fi。查看 `[OFF]`、`[INIT]`、`[UP]` 和 IP 地址即可判断当前状态。故障锁存时，右键长按优先用于故障确认。

### AP 热点直连

没有路由器或手机热点时，电脑、手机都可以直接连接板子发出的 Wi-Fi，无需互联网。

1. 未配网的板子首次开启 Wi-Fi 时会启动 AP。之前用过 STA 时，用 USB 连接 Studio，按 `4` 打开「无线与遥控」，点击「开启热点 (AP)」。
2. 在电脑或手机的 Wi-Fi 列表中选择板子热点。出厂名称为 `PowerMeter`，出厂密码为 `12345678`。如果系统提示没有互联网，请保持连接。
3. 打开[板载页面](http://192.168.4.1/)，或在本地 Studio 中切换到 Wi-Fi。

建议首次使用时修改 AP 密码。**只改热点名称会保留原密码。** 忘记密码时，通过 USB 在「板子自建热点密码 (AP)」输入新密码，点击「保存凭据并应用」，再用新密码连接。

### STA 连接手机热点或路由器

1. 用 USB 连接 Studio，按 `4` 打开「无线与遥控」。
2. 只在 STA 栏填写 2.4 GHz 手机热点或路由器的名称和密码，点击「保存凭据并应用」。板子已处于 STA 模式时会自动重连，否则再点「连接手机热点 / 路由器 (STA)」。AP 栏用于设置板子自己发出的热点。
3. 让电脑接入同一网络。等待板子 `INFO` 页显示 `[UP]`，使用该页显示的 IP。更换热点或重新连接后，分配的 IP 可能变化。

### 从 USB 切换到 Wi-Fi

在[本地 Studio](http://127.0.0.1:8175/) 保持 USB 连接。板子获取 IP 后，工作台会自动填入地址。等 HTTP 服务启动，点击顶栏或「无线与遥控」页 IP 旁的「切换到 Wi-Fi」。工作台读取状态和设置、核对设备 MAC 后才释放串口。**切换失败时保留 USB 连接**，可按中文提示检查网络和地址后重试。

切换按钮只改变工作台的连接方式。电脑需要先连上对应网络。部分板子在关闭串口时可能复位，建议切换成功并确认数据刷新后再开始监测。

换电脑时无需重新配网。新电脑连接同一网络后，用浏览器打开 `http://<板子 INFO 页显示的 IP>/` 即可使用板载页面。使用完整工作台时，在新电脑启动本地 Studio，选择「Wi-Fi HTTP」并填写当前 IP，或用 USB 自动识别后切换。

开关、AP/STA 模式和凭据变更后会保存到 NVS。**重启时，AP 恢复热点，STA 自动重连，已关闭的 Wi-Fi 继续保持关闭。** 再次用按键开启时沿用上次模式。若路由器更换或密码错误，可通过 USB 重新配网。切换网络时原有 HTTP 连接可能中断。

### 板上按键

| 按键 | 短按或按下 | 长按 1 秒 |
| --- | --- | --- |
| 左键 | 上一页 | 旋转屏幕 |
| 中键 | 按下立即请求关断 | 从关闭状态请求开通。若此次按下刚触发关断，须先松手再重新长按 |
| 右键 | 下一页 | `INFO` 页切换 Wi-Fi，波形页切换电流、功率或电压，故障锁存时执行本机确认 |

**断开网页或串口不会自动关断负载。** 需要关断时按下中键，或在已连接的工作台点击「紧急关断」。清除故障后仍保持关断，重新开通需单独操作。

## 从源码构建

功率计使用 ESP-IDF **v5.5.2**、LibXR **v2.0.1** 和 XRobot **1.0.1**。在已激活 ESP-IDF 环境的终端中，从仓库根目录执行以下命令。网页构建和固件打包使用 Node.js 22，Windows PowerShell 可用 `npm.cmd` 代替 `npm`。

```sh
git submodule update --init --recursive
python -m pip install xrobot==1.0.1
xrobot setup
npm --prefix web ci
```

XRobot 按 [xrobot.lock](xrobot.lock) 安装三个模块。INA228 使用 [xiaoshuaijie/INA228 的采样分支](https://github.com/xiaoshuaijie/INA228/tree/codex/ina228-sampling)，锁定在 [91708df](https://github.com/xiaoshuaijie/INA228/commit/91708dfba446ee95b22992f9a4a4c5aa840e77fe)。固件和主机测试在构建目录中应用 [ST7789 显示补丁](tools/st7789-display.patch)，无需修改模块检出目录。CI 使用 `xrobot setup --frozen` 校验锁文件。

首次安装默认选择 Pro。切换板型时应使用下方各自的配置和构建目录，避免复用其他板型的 sdkconfig。

Pro 的地址、分流电阻、Topic、ADC、触发间隔、重试和超时参数集中在 [User/xrobot.yaml](User/xrobot.yaml)。修改后重新生成代码。Pro 使用单次触发和软件积分，调整转换时间及平均次数时应同时核对转换超时和保护设置。详见[采样说明](docs/libxr-migration.md#42-传感器参数统一计量与积分)。

### Pro 版 · INA228

```sh
xrobot gen -c User/xrobot.yaml
idf.py -B build/pro -D "SDKCONFIG=build/pro/sdkconfig" -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;User/Config/pro.defaults" build
node tools/pack-firmware.mjs --build build/pro --variant pro --out dist/power-sample-pro.pmfw
```

### 普通版 · INA226

```sh
xrobot gen -c User/Config/normal.yaml
idf.py -B build/normal -D "SDKCONFIG=build/normal/sdkconfig" -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults" build
node tools/pack-firmware.mjs --build build/normal --variant normal --out dist/power-sample-normal.pmfw
```

两种板型共用生成文件 `User/xrobot_main.hpp`，切换板型时需重新执行对应的 `xrobot gen`。在同一工作目录依次构建。打包命令默认保留已有文件，确认需要覆盖时追加 `--force`。

### 测试与本地固件目录

```sh
npm --prefix web test
npm --prefix web run build
python tools/gen_web_assets.py --check
node tools/assemble-pages.mjs --boards web/boards.json --images dist --version local --out web/public
```

最后一条命令用于在 Studio 中预览已打包的固件。它会替换 `web/public/firmware/` 中的旧目录内容，缺少包的板型显示为不可用。

Linux 主机测试默认启用 ASan 和 UBSan。先按 [CI 工作流](.github/workflows/build.yml) 的 `host-tests` 步骤安装系统依赖并运行模块安装脚本。

```sh
cmake -S test/host -B build/host-test -DCMAKE_BUILD_TYPE=Debug
cmake --build build/host-test -j
ctest --test-dir build/host-test --output-on-failure
```

## 代码与文档

| 路径 | 内容 |
| --- | --- |
| [User/](User/) · [板型配置](User/Config/) | 外设初始化、引脚与传感器参数 |
| [main/application/](main/application/) | 计量、保护、按键、蜂鸣器与设置存储 |
| [ui/](main/application/ui/) · [XRobot 开机图案](main/application/ui/boot_logo.hpp) | ST7789 分条渲染、屏幕交互和开机动画 |
| [comms/](main/application/comms/) | USB JSON-line、HTTP REST、板载网页和 ESP-NOW |
| [web/](web/README.md) · [remote/](remote/README.md) | 工作台、协议、遥控器构建与配对 |
| [硬件与架构说明](docs/libxr-migration.md) | 引脚分配、任务职责、采样参数和验证范围 |
