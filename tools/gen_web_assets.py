#!/usr/bin/env python3
"""Generate the ESP32-C3's offline dashboard and enforce its flash budget."""

import argparse
import gzip
from pathlib import Path


DEFAULT_OUT = Path(__file__).resolve().parents[1] / "main/application/comms/web_assets.hpp"
BUDGET = 12288

HTML = r"""<!doctype html>
<html lang="zh-CN">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Power Sample · 板载监控</title>
<style>
*{box-sizing:border-box}
body{margin:auto;max-width:1100px;background:#0b1016;color:#a1b3c9;font:14px/1.6 system-ui,sans-serif;color-scheme:dark;--mint:#64ebc4;--red:#ff8990}
header,h2,.row{display:flex;align-items:center;gap:8px;flex-wrap:wrap}
header{position:sticky;top:0;background:#0b1016;padding:12px;z-index:1}
h1,h2,b{color:#f2f7ff;font-size:16px;margin:0}
h1:before{content:"∿";color:var(--mint);font-size:23px;margin-right:6px}
h2{justify-content:space-between;margin-bottom:12px}
main,.grid{display:grid;gap:12px;grid-template-columns:repeat(2,minmax(0,1fr))}
main{padding:0 12px}
section{background:#141e2a;border:1px solid #263448;border-radius:14px;padding:16px;overflow-wrap:anywhere}
.grid{gap:10px;margin-bottom:12px}
.three{grid-template-columns:repeat(3,minmax(0,1fr))}
b{display:block;font-variant-numeric:tabular-nums}
.big b{font-size:clamp(17px,5vw,25px);letter-spacing:-.04em;color:var(--mint)}
.big div:nth-child(2) b{color:#ffc36d}
.big div:last-child b{color:#7dbaff}
button,input{font:inherit;border-radius:8px;color:white;background:#25364a;border:1px solid #354a63;min-height:42px;padding:7px 10px}
input{display:block;background:#0b121c;width:100%;accent-color:var(--mint)}
input[type=checkbox]{width:20px;margin:0}
button{cursor:pointer;flex:auto;font-weight:600}
button:hover{filter:brightness(1.2)}
button:disabled{opacity:.5;cursor:default}
#stop{margin-left:auto;flex:none;background:#ce243c;border:0;padding:8px 14px}
.accent{background:var(--mint);border:none;color:#0b201c}
#state{font: bold 14px monospace;border-radius:6px;padding:6px;background:#233246}
[data-state=ON],#link{color:var(--mint)}
[data-state=FAULT_LATCHED],.warn,#link.warn{color:var(--red)}
#note{width:100%;overflow-wrap:anywhere}
#note:empty{display:none}
#lcd{display:grid;grid-template-columns:repeat(3,1fr)}
#limits label:last-child{grid-column:span 2}
/* monitor-css */
.monitor-grid{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:8px}
.monitor-grid input{padding:6px;margin:6px 0 12px}
.monitor-grid .above output{color:var(--red)}
.monitor-grid b{color:var(--mint)}
@media(max-width:500px),(min-width:801px) and (max-width:1070px){
.monitor-grid{grid-template-columns:100%}
.monitor-grid>div{display:grid;grid-template-columns:44% auto;gap:0 12px}
.monitor-grid label{grid-row:span 2}
}
canvas{width:100%;height:235px;display:block;background:#0b121c;border-radius:8px}
p{margin:10px 0}
footer{text-align:center;padding:22px}
@media(max-width:800px){main{grid-template-columns:100%}section{padding:12px}h1{font-size:14px}}
@media(max-width:490px),(min-width:801px) and (max-width:980px){
#controls,#lcd{display:grid;grid-template-columns:1fr 1fr}
#stop{padding:8px}#link{font-size:12px}
}
</style>
<header>
<h1>Power Sample</h1><span id="link">连接中</span>
<button id="stop">紧急关断 (OFF) · Esc</button>
<div id="note" role="status"></div>
</header>
<main>
<section>
<h2><span id="board">实时监控</span><span id="state">—</span></h2>
<div class="grid three big">
<div>电压 V<b id="v">—</b></div><div>电流 A<b id="i">—</b></div><div>功率 W<b id="w">—</b></div>
</div>
<div class="grid three">
<div>累计峰值 W<b id="peak">—</b></div><div>电能 mWh<b id="energy">—</b></div><div>电量 mAh<b id="charge">—</b></div>
<div>开通时长 s<b id="time">—</b></div><div>分流 mV<b id="shunt">—</b></div>
<div>采样 Hz<b id="rate">—</b></div><div id="temp" hidden>结温 °C<b id="die">—</b></div>
</div>
<div class="row" id="controls">
<button class="accent" id="on" disabled>开通输出 (ON)</button>
<button id="clear">清除故障</button><button id="reset">能量清零</button>
<button id="mute" disabled>蜂鸣静音切换</button>
</div>
<p id="fault"></p>
</section>
<section id="monitor"></section>
<section>
<h2>波形监控 <small id="span"></small></h2>
<canvas id="wave" aria-label="功率和电流的最小值与最大值"></canvas>
<p>竖线表示每个采样桶的最小值和最大值。</p>
</section>
<section>
<h2>输出保护</h2>
<form id="limits">
<div class="grid three">
<label>过压 V<input name="ovp_v" type="number" required min="0.001" max="100" step="any"></label>
<label>欠压 V<input name="uvp_v" type="number" required min="0" step="any"></label>
<label>启用欠压<input name="uvp_enabled" type="checkbox"></label>
<label>过流 A<input name="ocp_a" type="number" required min="0.001" max="500" step="any"></label>
<label>过温 °C<input name="otp_c" type="number" required min="0.01" max="150" step="any"></label>
<label>租约 ms<input name="remote_lease_ms" type="number" required min="200" max="60000"></label>
<label>ESP-NOW 信道<input name="espnow_channel" type="number" required min="1" max="14"></label>
</div>
</form>
<div class="row"><button id="read">读取设置</button><button id="save" class="accent">保存到 NVS</button></div>
</section>
<section>
<h2>Wi-Fi <small id="mode"></small></h2>
<div id="net"></div>
<p>留空保持不变。切换网络后可能需要重新连接。</p>
<div class="grid" id="wifi">
<label>板子自建热点名称 (AP)<input id="ap_ssid" autocapitalize="none"></label>
<label>AP 密码<input id="ap_pass" type="password" autocomplete="new-password"></label>
<label>手机热点名称 (STA)<input id="sta_ssid" autocapitalize="none"></label>
<label>STA 密码<input id="sta_pass" type="password" autocomplete="new-password"></label>
</div>
<div class="row">
<button data-mode="ap">应用 AP</button><button data-mode="sta">连接手机热点 (STA)</button><button data-mode="off">关闭 OFF</button>
</div>
</section>
<section>
<h2>ESP-NOW 遥控 <small id="pair"></small></h2>
<p id="remote"></p>
<div class="row"><button id="open">开启配对 (30s)</button><button id="close">关闭配对</button>
<button class="warn" id="forget">解除遥控配对</button></div>
</section>
<section>
<h2>系统诊断 <small id="rotation"></small></h2>
<b id="io"></b>
<p id="diag"></p>
<div class="row" id="lcd">
<button data-action="rotate">旋转 90°↔270°</button><button data-action="prev">上一页</button>
<button data-action="next">下一页</button><button data-action="diag_toggle">彩条诊断</button>
<button data-action="reinit">重初始化 LCD</button><button data-action="beep">蜂鸣测试</button>
</div>
</section>
</main>
<footer>完整四通道示波器、校准向导与四目标在线刷机请使用 Power Sample Studio。可在本地通过 HTTP 或 USB Web Serial 连接，刷机需 USB。</footer>
<script>
'use strict'
const $ = id => document.getElementById(id)
const show = (id,value) => $(id).textContent = value ?? '—'
const yes = b => b ? '是' : '否'
async function api(path,method='GET',body) {
  const ctl = new AbortController(), timer = setTimeout(()=>ctl.abort(),3000)
  try {
    const r = await fetch('/api/v1/'+path,{method,cache:'no-store',signal:ctl.signal,
      headers:{'Content-Type':'application/json'},body:JSON.stringify(body)})
    const d = await r.json()
    if (!r.ok || d.error || (d.result && d.result!=='OK')) throw Error(d.result || 'HTTP '+r.status)
    return d
  } finally { clearTimeout(timer) }
}

/* monitor-module */
const renderMonitor = mountMonitor($('monitor'),async body=>{
  await api('monitor','POST',body)
  statusView(await api('status'))
},e=>show('note','计数操作失败 · '+e.message),body=>api('monitor/history','POST',body))
let muted
function statusView({board,power:p,meter:m,net:n,monitor}) {
  renderMonitor(monitor,true,m.valid && p.sensor_online)
  show('link',m.valid?'实时':'采样无效')
  $('link').className=m.valid?'':'warn'
  show('board',board+' · '+m.sensor+(p.sensor_online?'':' 离线'))
  $('state').dataset.state=p.state
  show('state',p.state)
  $('on').disabled=p.state!=='OFF' || !m.valid
  $('mute').disabled=false
  muted=p.buzzer_muted
  show('mute',muted?'恢复蜂鸣':'蜂鸣静音')
  show('v',m.valid?m.bus_voltage_v?.toFixed(4):null)
  show('i',m.valid?m.current_a?.toFixed(4):null)
  show('w',m.valid?m.power_w?.toFixed(3):null)
  show('peak',m.peak_p)
  show('energy',m.energy_mwh)
  show('charge',m.charge_mah)
  show('rate',m.effective_hz)
  show('time',(p.on_duration_ms/1000).toFixed(1))
  show('shunt',m.valid && m.shunt_voltage_v!=null?(1000*m.shunt_voltage_v).toFixed(3):null)
  $('temp').hidden=!m.has_die_temp
  show('die',m.valid?m.die_temp_c:null)
  $('fault').className=p.fault_code?'warn':''
  show('fault',p.fault_code ?
    `故障 ${p.fault_code} · ${p.fault}　峰值 / 阈值 ${p.fault_peak} / ${p.fault_threshold}　条件已消除 ${yes(p.condition_cleared)}　本机已确认 ${yes(p.local_confirmed)}` :
    '无锁存故障')
  show('mode',n.mode.toUpperCase()+' · '+n.ssid)
  show('net',`IP ${n.ip} · MAC ${n.mac} · 信道 ${n.channel} · RSSI ${n.rssi} dBm · 客户端 ${n.sta_clients}`)
  show('pair',n.pairing_active?'配对中':'配对窗口已关闭')
  show('remote',`${n.remote_paired?'已配对':'未配对'} · ${n.remote_linked?'已连接':'未连接'} · ${n.remote_mode} · MAC ${n.remote_mac} · RSSI ${n.remote_rssi} dBm · 租约剩余 ${p.remote_lease_remaining_ms} ms`)
}
function diagnostics(d) {
  const c=d.gpio10_command,l=d.gpio10_level
  show('io','IO10 指令 '+(c==null?'—':c?'ON':'OFF')+' · 实际电平 '+(l==null?'—':l?'高':'低')+(c!=null&&l!=null&&c!==l?' · 不一致':''))
  $('io').className=c!=null&&l!=null&&c!==l?'warn':''
  show('rotation',d.rotation+'°')
  show('diag',`页面 ${d.page} · ${d.fps} FPS · ${d.frame_ms} ms/帧 · 错误 ${d.errors} · 栈余量 UI / 输入 ${d.ui_stack_free} / ${d.input_stack_free} B`)
}

function plot({buckets:b,bucket_span_ms:ms}) {
  const canvas=$('wave'), w=canvas.clientWidth, h=canvas.clientHeight, scale=devicePixelRatio || 1
  canvas.width=w*scale
  canvas.height=h*scale
  const c=canvas.getContext('2d')
  c.scale(scale,scale)
  c.font='12px monospace'
  show('span',b.length?b.length+' 桶 · '+ms+' ms/桶':'等待采样')
  if (!b.length) return
  const last=b[b.length-1][0], age=r=>(last-r[0])>>>0
  const span=Math.max(ms,age(b[0])), width=w-76
  c.fillStyle='#243345'
  for(let i=0;i<=6;i++) c.fillRect(64+i*width/6,12,1,190)
  for(let y=12;y<=202;y+=38) c.fillRect(64,y,width,1)
  function trace(k,y,unit,color) {
    const lo=Math.min(...b.map(r=>r[k])), hi=Math.max(...b.map(r=>r[k+1]))
    const level=v=>y+(hi===lo?38:76*(hi-v)/(hi-lo))
    c.fillStyle=c.strokeStyle=color
    c.fillText(hi.toFixed(3),6,y+8,54)
    c.fillText(unit,6,y+42)
    c.fillText(lo.toFixed(3),6,y+76,54)
    c.beginPath()
    for (const r of b) {
      const x=64+width*(1-age(r)/span), top=level(r[k+1]), bottom=level(r[k])
      c.fillRect(x,top,1.5,Math.max(1,bottom-top))
      c.lineTo(x,(top+bottom)/2)
    }
    c.stroke()
  }
  trace(5,12,'功率 W','#7dbaff')
  trace(3,126,'电流 A','#ffc36d')
  c.fillStyle='#a1b3c9'
  c.fillText(-span/1000+' s',64,224)
  c.fillText('0 s',w-32,224)
}

async function poll(path,view,fail,delay) {
  try { view(await api(path)) } catch { fail() }
  setTimeout(()=>poll(path,view,fail,delay),delay)
}
poll('status',statusView,()=>{
  renderMonitor(null,false)
  show('link','连接中断 · 数据已过期')
  $('link').className='warn'
  $('on').disabled=$('mute').disabled=true
  $('state').dataset.state=''
  show('state','—')
},400)
poll('waveform',plot,()=>show('span','波形已过期'),900)
poll('diagnostics',diagnostics,()=>{show('io','');show('diag','诊断读取失败')},2000)

let latest=0
async function run(task) {
  const id=++latest
  show('note','请求中…')
  try {
    await task()
    if(id===latest) {
      show('note','请求成功，请核对设备状态')
      setTimeout(()=>{if(id===latest) show('note','')},4000)
    }
  } catch(e) {
    if(id===latest) show('note','请求失败，请核对设备状态 · '+e.message)
  }
}
const post=(path,data={})=>run(()=>api(path,'POST',data))
const put=(path,data)=>run(()=>api(path,'PUT',data))
$('stop').onclick=()=>put('output',{enabled:false})
document.addEventListener('keydown',e=>{
  if(e.key==='Escape') $('stop').click()
})
$('on').onclick=()=>window.confirm('确认负载可以上电，开通输出？') && put('output',{enabled:true})
$('clear').onclick=()=>post('fault/clear')
$('reset').onclick=()=>window.confirm('清零累计电能和电量？') && post('energy/reset')
$('mute').onclick=()=>put('settings',{buzzer_mute:!muted})
$('open').onclick=()=>post('remote/pair',{enabled:true})
$('close').onclick=()=>post('remote/pair',{enabled:false})
$('forget').onclick=()=>window.confirm('解除遥控配对？') && post('remote/pair',{enabled:false,clear_peer:true})
for(const btn of document.querySelectorAll('[data-action]'))
  btn.onclick=()=>post('display',{action:btn.dataset.action})

const limits=$('limits')
async function readSettings() {
  const {settings:s}=await api('settings')
  for(const el of limits.elements) {
    if(el.type==='checkbox') el.checked=s[el.name]
    else el.value=s[el.name]
  }
  for(const key of ['ap_ssid','sta_ssid']) $(key).placeholder=s[key]
}
$('read').onclick=()=>run(readSettings)
$('save').onclick=()=>{
  if(!limits.reportValidity()) return
  const patch={}
  for(const el of limits.elements) patch[el.name]=el.type==='checkbox'?el.checked:el.valueAsNumber
  if(patch.uvp_v>=patch.ovp_v) return show('note','欠压值须低于过压值')
  if(window.confirm('立即应用保护设置并写入 NVS？')) put('settings',patch)
}
for(const btn of document.querySelectorAll('[data-mode]')) btn.onclick=()=>{
  const mode=btn.dataset.mode, data={mode}
  const fields=document.querySelectorAll('#wifi input')
  if(mode!=='off') for(const el of fields) {
    if(!el.value) continue
    const n=new TextEncoder().encode(el.value).length
    if(el.type==='password'?n<8 || n>64:n>32) return show('note','SSID 最多 32 字节，密码 8–64 字节')
    data[el.id]=el.value
  }
  if(!window.confirm('切换 Wi-Fi 至 '+mode.toUpperCase()+'？当前连接可能中断。')) return
  for(const el of fields) if(el.type==='password') el.value=''
  post('wifi',data)
}
readSettings().catch(()=>{if(!latest) show('note','设置读取失败，请重新读取')})
</script>
</html>
"""


def make_header(gz, raw_size):
    rows = "\n".join(
        "    " + ", ".join(f"0x{b:02x}" for b in gz[i:i + 12]) + ","
        for i in range(0, len(gz), 12)
    )
    return f"""// Generated by tools/gen_web_assets.py. Do not edit.
#pragma once

#include <cstddef>
#include <cstdint>

namespace power_meter::comms
{{

inline constexpr const char* kIndexHtmlContentType = "text/html; charset=utf-8";
inline constexpr const char* kIndexHtmlContentEncoding = "gzip";

// {raw_size} B HTML -> {len(gz)} B gzip.
// clang-format off
inline constexpr uint8_t kIndexHtmlGzip[] = {{
{rows}
}};
// clang-format on

inline constexpr size_t kIndexHtmlGzipLen = sizeof(kIndexHtmlGzip);

}}  // namespace power_meter::comms
""".encode("ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT, help="C++ header path")
    parser.add_argument("--check", action="store_true", help="fail if header differs")
    parser.add_argument("--dump-html", type=Path, help="also write the uncompressed page")
    args = parser.parse_args()
    monitor = (Path(__file__).resolve().parents[1] / "web/src/monitor.js").read_text(encoding="utf-8")
    styles = (Path(__file__).resolve().parents[1] / "web/public/css/monitor.css").read_text(encoding="utf-8")
    html = HTML.replace("/* monitor-module */", monitor.replace("export ", ""))
    html_bytes = html.replace("/* monitor-css */", styles).encode("utf-8")
    gz = gzip.compress(html_bytes, compresslevel=9, mtime=0)
    # Python 3.11/3.12 delegate the OS byte to zlib. Use gzip's portable value.
    gz = gz[:9] + b"\xff" + gz[10:]
    if len(gz) > BUDGET:
        parser.error(f"gzip size {len(gz)} B exceeds {BUDGET} B")
    header = make_header(gz, len(html_bytes))
    if args.dump_html:
        if args.dump_html.resolve() == args.out.resolve():
            parser.error("--dump-html must differ from --out")
        args.dump_html.write_bytes(html_bytes)
    if args.check:
        if not args.out.is_file() or args.out.read_bytes() != header:
            parser.error(f"stale or missing header: {args.out}")
    else:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_bytes(header)
    print(f"{'Checked' if args.check else 'Generated'} {args.out.name}: "
          f"{len(html_bytes)} B HTML, {len(gz)} B gzip, {len(header)} B header")


if __name__ == "__main__":
    main()
