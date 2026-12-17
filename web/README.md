# Power Sample Studio

面向 ESP32-C3 功率计的静态工作台，支持普通版 INA226 和 Pro 版 INA228。没有硬件时，在顶栏选择「离线演示」并连接，或在「连接与外观」选择电机、脉冲、恒流、过流四种场景之一。

## 本地运行

在仓库根目录运行以下命令。CI 使用 Node.js 22。Windows PowerShell 可直接使用 `npm.cmd`，其他平台用 `npm`。

```powershell
npm.cmd --prefix web ci
npm.cmd --prefix web test
npm.cmd --prefix web run build
python -m http.server 8175 --bind 127.0.0.1 --directory web/public
```

打开 [本机工作台](http://127.0.0.1:8175/)。构建生成 `web/public/app.js` 和 `web/public/app.js.LEGAL.txt`。开发时可在另一个终端运行 `npm.cmd --prefix web run dev` 监听源码，修改后刷新浏览器。旧版刷机工具可独立执行 `npm.cmd --prefix web-flash test` 回归。

## 部署到 GitHub Pages

1. 将 `web/`、[部署工作流](../.github/workflows/deploy-pages.yml) 和固件源文件提交到仓库。保留 `web/package-lock.json`。协议单测会读取 [main/application/app_types.hpp](../main/application/app_types.hpp) 对照枚举，首次发布前请确保该文件已纳入版本控制。
2. 在仓库的 **Settings → Pages → Build and deployment → Source** 选择 **GitHub Actions**。可参考 [GitHub 发布源设置](https://docs.github.com/en/pages/getting-started-with-github-pages/configuring-a-publishing-source-for-your-github-pages-site)。
3. 推送涉及 `web/**` 或工作流本身的变更到 `main`，也可从 **Actions → Deploy Power Sample Studio → Run workflow** 手动触发。
4. 工作流安装锁定依赖、运行单测并构建，只上传 `web/public`。在 `deploy` 作业的 `github-pages` 环境打开发布地址，通常为 `https://<owner>.github.io/<repo>/`。资源均使用相对路径。

## 连接与操作

| 方式 | 如何使用 |
| --- | --- |
| USB 串口 | 在桌面 Chrome / Edge 通过 HTTPS 或本机回环地址打开。关闭占用串口的监视器，连接 USB 数据线，选择「USB 串口 → 连接」并授权设备。使用 115200 8N1，增强固件可选 20 ms（最高 50 Hz），旧固件可尝试 50 ms 或更慢。详见 [Web Serial API](https://developer.mozilla.org/en-US/docs/Web/API/Web_Serial_API)。 |
| Wi-Fi HTTP | 让电脑接入设备所在网络，在本机 HTTP 页面选择「Wi-Fi HTTP」，输入设备地址，例如 `192.168.4.1`。使用 REST v1 轮询，实际速率受网络和设备响应时间影响。HTTPS 页面向局域网 HTTP 设备发起请求涉及 [Mixed Content](https://developer.mozilla.org/en-US/docs/Web/Security/Defenses/Mixed_content)，工作台会在请求前拦截并提示。请改用本地 HTTP 预览或 USB。 |
| 离线演示 | 只使用浏览器模拟数据。默认输出开通。过流演示会锁存故障，清除后保持关断。切换场景保留输出状态，需要时重新确认开通。演示终端只模拟回显。 |

- **输出与保护** 支持读取、撤销、导入和导出配置。导入只填表，写入 NVS 需另行确认。断开监控不会自动关断设备，操作后请核对设备状态。
- **校准与诊断** 的零点向导采集接下来 2 秒的实时样本，默认只校电流。请确保所选通道实际为零，关断负载时母线仍可能有电压。先写入零点，再输入标准表读数反算增益，核对误差并确认写入。配对、bench 和原始命令终端仅支持 USB 与演示。终端每行最多 256 字节，保留最近 500 行。
- **固件与开机动画** 支持本地校验 `.pmfw`。先核对实际板型，断开负载并备份数据。USB 监控占用端口时须先确认释放。动画编辑器可离线导出 240 × 135 RGB565 的 `boot_logo.hpp`，需集成后重编译固件。
- **连接与外观** 中的采样周期、缓冲容量、自动重连、主题和壁纸按浏览器站点保存。会话日志支持按级别和关键字筛选，导出包含 `time`（ISO 8601）、`level`、`message` 的 JSON 数组。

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
| `1` 至 `6` | 依次切换总览、波形、输出、校准、固件、设置。 |
| `Space` | 冻结或继续示波器。历史回放中禁用。数字键与空格在输入控件获得焦点时不触发。 |
| 滚轮 / 拖动 | 以鼠标位置缩放 / 平移历史窗口，并冻结画面。「实时跟随」恢复。 |
| A/B 测量 | 勾选后在波形上点击放置两条游标，拖动调整。区间电能、电量分别对电压乘电流和电流做梯形积分。 |
| 单次锁存 | 选择通道、边沿和阈值。命中时冻结，点击「重新武装」继续等待。 |
