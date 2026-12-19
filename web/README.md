# Power Sample Studio

Power Sample Studio 是 ESP32-C3 功率计的静态工作台，支持普通版 INA226 和 Pro 版 INA228。通过 USB 或 Wi-Fi 监控功率计，也可以通过 USB 给两款功率计和两款 ESP-NOW 遥控器刷机。

只需查看读数或操作设备时，开启设备 Wi-Fi，接入同一网络，直接访问 `http://<设备IP>/`。板载页由 ESP32-C3 提供，gzip 后 ≤ 12 KB，手机和桌面均可离线使用。它提供实时读数、本次峰值与超限计数、紧急关断、功率与电流波形、保护设置、配网、遥控配对和屏幕诊断。完整四通道示波器、校准向导和四目标在线刷机请使用 Studio。

## 本地运行

在仓库根目录运行以下命令。CI 使用 Node.js 22。Windows PowerShell 可直接使用 `npm.cmd`，其他平台用 `npm`。

```powershell
npm.cmd --prefix web ci
npm.cmd --prefix web test
npm.cmd --prefix web run build
python -m http.server 8175 --bind 127.0.0.1 --directory web/public
```

打开 [本机工作台](http://127.0.0.1:8175/)。构建生成 `web/public/app.js` 和 `web/public/app.js.LEGAL.txt`。开发时可在另一个终端运行 `npm.cmd --prefix web run dev` 监听源码，修改后刷新浏览器。要在本地预览在线固件列表，还需按下文的组装步骤生成目录。

## 连接与协议

**板上 Wi-Fi 开关**　首次启动默认关闭。从主屏短按左键一次到第 5 页 `INFO`，长按右键 1 秒切换 Wi-Fi。故障锁存时，右键长按仍用于故障确认。开关、模式和凭据变更立即保存。重启时，AP 模式恢复热点，STA 模式自动连接已保存的路由器，关闭状态保持关闭。关闭后再次开启沿用上次的 AP 或 STA 模式。负载输出始终在上电时关闭。

**配网**　用 USB 连接后按 `4` 打开「无线与遥控」。电脑直连板子时使用 AP。更换手机热点或路由器时只改 STA，点击「保存凭据并应用」。若当前未处于 STA 模式，再点「连接手机热点 / 路由器 (STA)」。详见[热点直连与换网步骤](../README.md#wi-fi-与板上按键)。

| 方式 | 如何使用 |
| --- | --- |
| USB 串口 | 在桌面 Chrome / Edge 通过 HTTPS 或本机回环地址打开。关闭占用串口的监视器，连接 USB 数据线，选择「USB 串口 → 连接监控」并授权设备。使用 115200 8N1，增强固件可选 20 ms（最高 50 Hz），旧固件可尝试 50 ms 或更慢。详见 [Web Serial API](https://developer.mozilla.org/en-US/docs/Web/API/Web_Serial_API)。 |
| Wi-Fi HTTP | 让电脑接入设备所在网络。USB 连接后本地工作台自动填入设备 IP，HTTP 服务启动后可点「切换到 Wi-Fi」。工作台读取设备状态和设置，核对 MAC 一致后释放 USB。也可手动选择「Wi-Fi HTTP」并输入 INFO 页的 IP，直连板子热点时通常为 `192.168.4.1`。使用 REST v1 轮询，实际速率受网络和设备响应时间影响。HTTPS 页面向局域网 HTTP 设备发起请求涉及 [Mixed Content](https://developer.mozilla.org/en-US/docs/Web/Security/Defenses/Mixed_content)，请使用本地 HTTP 预览或 USB。 |
| 离线演示 | 只使用浏览器模拟数据。默认输出开通。过流演示会锁存故障，清除后保持关断。切换场景保留输出状态，需要时重新确认开通。演示终端只模拟回显。 |

### Wi-Fi 连接排查

| 现象 | 处理方法 |
| --- | --- |
| USB 已连接，未出现「切换到 Wi-Fi」 | 查看「无线与遥控」。确认板子已获取有效 IP 且 HTTP 服务显示「运行中」。若 IP 一直为空，检查 STA 热点是否开启、名称和密码是否正确。 |
| 访问超时或无法访问 | 核对 `INFO` 页当前 IP。AP 模式下连接板子热点，STA 模式下连接同一个路由器或手机热点。在浏览器打开 `http://<设备 IP>/` 测试，并检查浏览器的本地网络访问权限。 |
| 无法确认是同一块板子 | 切换会保留 USB 连接。打开 `http://<设备 IP>/api/v1/status`，将 `net.mac` 与 USB 连接下「无线与遥控」的「本机 MAC」核对，确认连接了正确的热点和设备后重试。 |

### 设备协议

USB JSON-line v1 的命令每行最多 **384 B**，按 UTF-8 字节计，含 JSON 封装。Wi-Fi HTTP REST v1 使用下表中的路径。两种连接都支持以下设备操作。

| 功能 | USB `cmd` | HTTP REST v1 |
| --- | --- | --- |
| 遥测、故障和链路状态 | `status`、`stream` | `GET /api/v1/status` |
| 输出、清除故障、能量清零 | `output`、`clear_fault`、`reset_energy` | `PUT /api/v1/output`、`POST /api/v1/fault/clear`、`POST /api/v1/energy/reset` |
| 保护阈值、静音、遥控策略 | `settings` | `GET /api/v1/settings`、`PUT /api/v1/settings` |
| 超限历史 | `monitor_history` | `POST /api/v1/monitor/history` |
| 监测开始、停止、清空 | `monitor` | `POST /api/v1/monitor`，结果见状态中的 `monitor` |
| 校准读取与写入 | `calibrate` | `GET /api/v1/settings` 中的 `calibration`、`POST /api/v1/calibrate` |
| AP / STA 凭据和在线切换 AP、STA、OFF | `wifi` | `POST /api/v1/wifi` |
| ESP-NOW 配对、关闭窗口、解除配对 | `pair` | `POST /api/v1/remote/pair` |
| IO10 与系统诊断 | `diagnostics` | `GET /api/v1/diagnostics` |
| 旋转、翻页、彩条、重初始化、蜂鸣测试 | `display` | `POST /api/v1/display` |

Wi-Fi HTTP 还提供 **120 桶硬件极值包络**。在「波形监控」收到 `GET /api/v1/waveform` 数据后，可切换「硬件极值包络」查看轮询间隔内的波峰。每桶依次包含毫秒时间戳和电压、电流、功率各自的最小值与最大值。各通道极值可能出现在不同时刻，包络模式隐藏第四通道，停用区间平均和积分。需要计算电能、电量时请切回实时遥测。

### IO10 输出回读

连接实机后按 `5`，在「校准与诊断」的「IO10 与系统诊断」查看控制指令、引脚实际电平和比对结果。Studio 约每秒刷新一次，也可点「立即刷新」。板载 Wi-Fi 网页的「系统诊断」约每两秒刷新一次。

固件通过 USB 和 HTTP 返回 `gpio10_command`（开通为 `true`）和 `gpio10_level`（高电平为 `true`）。指令 ON 配低电平或指令 OFF 配高电平时，网页标出「不一致」。若采样跨越开关切换或回读不可用，电平为 `null`，请等下一次刷新。旧固件可能不提供这两个字段。

回读仅反映采样时刻 IO10 的数字电平，无法确认负载端电压或捕捉两次采样之间的短脉冲。诊断不会开关输出或修改保护策略。

## 本次监测

板载页和 Studio 运行总览共用一轮监测。输入上限后点击「开始计数」，三个通道的上限均可选，单位分别为 W、V、A。开始后上限锁定，停止后可设置下一轮。功率和电流取绝对值，电压按实际值比较。首次采样已超限也记一次，回到上限或以下后可再次计数。计数不触发关断。选择接近空载噪声的上限时，读数波动也会产生多次越限。

**连续超限如何计数**　如果电压连续 100 个采样点高于 4.1 V，页面会显示 1 次超限事件、100 个超限采样点。状态为「超限中」，直到电压回到 4.1 V 或以下。下一次超过时，事件数加 1。停止计数会结束尚未结束的事件，并冻结所有统计值。

**查看事件**　点击「超限事件」旁的次数，或展开「超限事件明细」选择通道。点击事件编号可查看起止时间、持续时长、超限点数、峰值和超出量。时间从本轮开始算起，每页显示 20 条。「最早」可直接跳到第一条所在页。

**合并导出**　停止计数，等待页面提示「已同步」，点击「导出三通道 CSV」。文件按事件开始时间排序，包含电压、电流、功率的事件明细和各通道统计，时间单位为毫秒。未设上限或没有事件的通道会保留一行摘要。也可在明细里导出单个通道。运行期间导出的是当时的快照，未结束事件的结束时间留空。

**刷新与重连**　新版设备为每个通道保存本轮最多 13,430 次事件。任一通道达到上限并结束该事件时，本轮自动停止，已有明细保留。浏览器只缓存最近同步的监测数据，不保存网络密码。离线时可查看和导出已同步的副本。刷新后若显示「离线」，请重新连接原设备补齐断开期间的记录。不同设备、浏览器或站点之间不共享浏览器缓存。离线演示数据不会覆盖实机缓存。

例如 `{"action":"start","power":100,"voltage":25,"current":5}`。停止和清空分别发送 `{"action":"stop"}`、`{"action":"reset"}`。USB JSON-line 另加 `cmd` 为 `monitor`、`v` 为 1 和请求编号。运行中不可重开或清空。状态返回 `running`、有效样本数 `samples` 和三个通道的 `limit`、`peak`、`count`、`above`。上限未设置时 `limit` 为 `null`。

状态中的 `monitor.session` 标识本轮监测。各通道的 `count` 统计事件，`over_samples` 统计超限点数，`over_ms` 是累计超限毫秒数。`above` 为真时，`active` 包含当前事件的开始时间、时长、峰值和点数。发送 `{"channel":"voltage","session":12345,"since":0,"paged":true}` 时，请将 `session` 换成当前会话值。响应中的 `total` 是已结束事件总数，`next` 是已返回的末条序号，将它用作下一次的 `since`，直到 `next` 达到 `total`。每页最多 40 条，每条依次为开始毫秒数、持续毫秒数、峰值、超限点数、结束毫秒数。未启用分页的旧客户端仍读取最近 64 条的三字段格式。

**保留范围**　设备持续供电且未复位时，断开 Wi-Fi 页面不会中止监测。关闭 USB 串口可能使设备复位。复位后设备保留已写入的记录，运行中的监测标为中止，突然断电可能丢失尚未写入的尾部数据。开新一轮、清空本次或擦除 Flash 前请先导出。旧固件未保留的记录无法补算。

## 七个视图

| 快捷键 | 视图 | 主要操作 |
| --- | --- | --- |
| `1` | 运行总览 | 查看板型、传感器、输出状态、电压、电流、功率、累计量和故障。 |
| `2` | 波形监控 | 查看电压、电流、功率和结温或电能，设置触发、游标，导出并回放波形。 |
| `3` | 输出与保护 | 确认开通、关断、清除故障、能量清零。读取、撤销、导入或导出保护和遥控策略。导入只填表，写入 NVS 前需确认。 |
| `4` | 无线与遥控 | 查看 SSID、IP、MAC、信道、RSSI、客户端和遥控租约。修改凭据、切换网络，管理 ESP-NOW 配对。 |
| `5` | 校准与诊断 | 做零点和增益校准，比对 IO10 指令和实际电平，查看 ST7789 方向、页码、FPS、帧耗时、错误和任务栈余量，控制屏幕和蜂鸣器。原始命令终端（含 `bench`）限 USB 或演示，保留最近 500 行。 |
| `6` | 固件与开机动画 | 从同源目录选择四个目标之一或载入本地 `.pmfw`。动画编辑器可导出 240 × 135 RGB565 的 `boot_logo.hpp`，集成后需重编译。 |
| `7` | 连接与外观 | 按站点保存采样周期、缓冲容量、自动重连、主题和壁纸。选择电机、脉冲、恒流或过流演示，按级别和关键字筛选日志并导出 JSON。 |

**输出与断线**　断开监控不会自动关断输出。开通前确认负载可上电，操作后核对设备状态。需要紧急关断时使用顶栏红色按钮或 `Esc`。

**配网与遥控**　SSID 最多 32 字节，密码 8–64 字节。设备不回显密码，界面留空时保留原密码。Studio 可单独勾选清除密码。切换模式或修改当前网络凭据可能中断 HTTP，请通过新地址或 USB 重连。开启配对窗口后有 30 秒完成配对。关闭窗口会保留遥控器，确认解除配对才会发送 `{"enabled":false,"clear_peer":true}`。

**校准与屏幕**　零点向导采集接下来 2 秒的样本，默认只校电流。确保所选通道实际为零，关断负载后母线仍可能带电。先写入零点，再输入标准表读数反算增益，核对误差并确认写入。写入后自动回读核对四项参数，失败时保留草稿，请先重新读取设备值再决定是否重试。屏幕命令的 `action` 支持 `rotate`（90° ↔ 270°）、`prev`、`next`、`diag_toggle`、`diag_on`、`diag_off`、`reinit` 和 `beep`。

## 固件打包、发布与 GitHub Pages

按 `6` 打开「固件与开机动画」。顶栏「连接监控」用于查看遥测、开通或关断负载。USB 监控时关断输出后可点「USB 监控复位」。烧录前关断输出并断开负载，点击「连接烧录串口」，按提示结束监控并授权 USB。在线刷机通过 HTTP 获取固件，所有设备读写均使用 **USB Web Serial**。只支持未启用安全启动、加密或受限下载的 4 MiB ESP32-C3。

**何时按 BOOT**　先尝试自动连接。若失败或设备处于深度休眠，按住 BOOT（功率计左键 / GPIO9），短按并松开 RESET，然后松开 BOOT。没有 RESET 时，按住 BOOT 插入 USB，等端口出现后松开。勾选「已手动进入下载模式」后再连接。备份、擦除、写入和正常复位期间均无需按住 BOOT。

| 操作 | 范围和结果 |
| --- | --- |
| 读取分区表 | 连接后自动从 `0x8000` 读取，可手动刷新。载入固件后按名称对比偏移、大小、类型、子类型和标志。表损坏时仅展示可识别条目。 |
| 备份完整 Flash | 无需选择固件。读取 `0x000000–0x3fffff`，比对整片 MD5 后下载原始 `.bin`。确认文件已保存且大小为 4,194,304 字节。备份可能包含密码、配对密钥和历史记录，请妥善保管。备份文件不能当作 `.pmfw` 导入。 |
| 正常升级 | 默认模式，仅在分区表完全一致时可用。引导程序一致时只写应用，否则分三段写入。保留 NVS、配对和监测历史。请核对实际硬件，分区相同无法证明板型相同。 |
| 首次安装 | 用于空板、旧分区迁移或清空重装。确认后全片擦除并校验，再依次写入引导程序、分区表和应用。设置、校准、配对和监测历史都会丢失。 |
| 手动擦除全片 | 无需固件。确认后仅擦除并校验，不会烧录。设备留在下载模式，需安装固件后才能正常启动。 |
| 复位设备 | 结束烧录连接并请求重启。仅点击「断开烧录」时可能仍处于下载模式。若未正常启动，请松开 BOOT 并短按 RESET，然后重新连接监控。 |

### 本地工具

采用 XRDAP-ESP 风格的板型清单与独立命令行工具。在仓库根目录执行，下列尖括号表示需替换的参数，方括号表示可选项。

```text
node tools/pack-firmware.mjs --build <dir> --variant <normal|pro|remote-portable|remote-estop|dev> --out <file.pmfw> [--force]
node tools/assemble-pages.mjs --boards web/boards.json --images <dir> --version <tag> --out web/public
python tools/gen_web_assets.py [--check]
```

- [打包工具](../tools/pack-firmware.mjs) 从 ESP-IDF 构建目录读取 `flasher_args.json` 和三个镜像，校验并生成 `.pmfw`。仅需覆盖已有文件时加 `--force`。`dev` 供开发打包，正式目标为普通版、Pro 版、便携遥控和常在线急停遥控。
- [组装工具](../tools/assemble-pages.mjs) 按 [boards.json](boards.json) 中的文件名匹配镜像目录里的 `.pmfw` 和可选的 `*-merged.bin`，校验板型与项目，将文件和带 SHA-256 的 `catalog.json` 写入 `web/public/firmware/`。缺包的目标显示为不可用。省略 `--images` 可仅发布板型列表。请将输入镜像另存，组装会替换输出目录中的旧固件。
- [板载页生成器](../tools/gen_web_assets.py) 仅需 Python 3 标准库。修改脚本中的 HTML 后重新生成 [web_assets.hpp](../main/application/comms/web_assets.hpp)，再重编译功率计固件。`--check` 逐字节检查，`--out <path>` 指定头文件，`--dump-html <path>` 另存未压缩页面。gzip 超过 8,192 B 时生成失败。

### 自动发布

1. 在仓库 **Settings → Pages → Build and deployment → Source** 选择 **GitHub Actions**。
2. 推送 `v*` 标签触发 [build.yml](../.github/workflows/build.yml)。格式检查、Linux 主机测试、Web 测试与构建、ESP-IDF 四目标矩阵构建通过后，GitHub Release 发布四组 `.pmfw`、`*-merged.bin` 和 `SHA256SUMS`。
3. **Build & Release** 成功后，`workflow_run` 自动触发 [deploy-pages.yml](../.github/workflows/deploy-pages.yml)。工作流测试并构建 Studio，默认下载最新正式 Release，组装目录并将 `web/public` 发布到 GitHub Pages。页面和在线刷机文件同源。尚无正式版本时仍可部署并使用本地包。
4. 向 `main` 推送涉及 `web/**`、`tools/**` 或部署工作流的变更也会触发部署。手动运行 **Deploy Power Sample Studio** 时可用 `release_tag` 指定版本。

## 波形文件

在「波形监控」选择文件或拖到画布回放。CSV、JSON 均使用 UTF-8，单文件最多 24 MiB，包含 1 至 60,000 个点，时间戳以毫秒为单位且不得倒序。导出包含当前实时缓冲或冻结快照的全部点。暂停和回放期间，实时采样仍进入独立缓冲。退出回放后恢复跟随。

**CSV** 使用英文逗号和固定表头。各列依次为时间、电压、电流、功率、结温、累计电能、累计电量。数值使用小数点，缺失结温留空，其余列必须为有限数。

```csv
ts_ms,voltage_v,current_a,power_w,die_temp_c,energy_mwh,charge_mah
0,24,2,48,,0,0
20,24,2,48,,0.266667,0.011111
```

**会话 JSON** 使用 `version: 1` 和 `points` 数组。每点必须包含有限数值 `tsMs`、`voltageV`、`currentA`、`powerW`。缺失结温可写 `null`，省略累计量时按 0 载入。`meta` 记录导出时的布局和第四通道，回放时可自行切换。

```json
{
  "version": 1,
  "meta": {"layout": "split", "fourth": "energyMwh"},
  "points": [
    {"tsMs": 0, "voltageV": 24, "currentA": 2, "powerW": 48, "dieTempC": null, "energyMwh": 0, "chargeMah": 0},
    {"tsMs": 20, "voltageV": 24, "currentA": 2, "powerW": 48, "dieTempC": null, "energyMwh": 0.266667, "chargeMah": 0.011111}
  ]
}
```

保护档案 `protection.json` 是独立的 10 字段对象。数值字段为 `ovp_v`、`uvp_v`、`ocp_a`、`otp_c`、`remote_lease_ms`、`espnow_channel`，后两项为整数。布尔字段为 `uvp_enabled`、`buzzer_mute`、`allow_remote_enable`、`allow_remote_fault_clear`。故障档案和日志也使用 JSON，均不可作为波形回放。

## 快捷键与鼠标

| 操作 | 效果 |
| --- | --- |
| `Esc` | 有确认框时先取消。无确认框时向已连接设备发送紧急关断。顶栏红色按钮可直接关断。 |
| `1–7` | 按上表顺序切换七个视图。 |
| `Space` | 冻结或继续示波器。历史回放中禁用。数字键与空格在输入控件获得焦点时不触发。 |
| 滚轮 / 拖动 | 以鼠标位置缩放 / 平移历史窗口，并冻结画面。「实时跟随」恢复。 |
| 横轴显示时长 | 5 秒至 5 分钟表示波形可见时间范围。「全部缓存」显示当前保留的所有点。采样间隔由顶栏单独设置。 |
| 手动 A/B 测量 | 勾选后画面冻结，缓存首个点为 0 秒。输入 A、B，满足 0 ≤ A < B ≤ 缓存时长，点「计算区间」。可点击波形放置游标，拖动调整。区间电能、电量分别对电压乘电流和电流做梯形积分。 |
| 单次锁存 | 选择通道、边沿和阈值。命中时冻结，点击「重新武装」继续等待。 |
