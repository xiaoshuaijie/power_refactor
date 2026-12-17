import { icon } from './icons.js'

export function splashHeader(data, duration = 1200, xrobot = false) {
  if (data.length !== 240 * 135 || !Number.isInteger(duration) || duration < 500 || duration > 5000) {
    throw new RangeError('无效画布或时长')
  }
  const lines = [];
  for (let i = 0; i < data.length; i += 10) {
    lines.push('    ' + Array.from(data.slice(i,i+10), p => '0x' + p.toString(16).padStart(4,'0')).join(', ') + ',');
  }
  return `#pragma once
#include <cstdint>

namespace MeterSplash
{
inline constexpr uint32_t DURATION_MS = ${duration};
inline constexpr uint16_t LOGO[240 * 135] = {
${lines.join('\n')}
};
/**
 * @brief 渲染一行 RGB565 像素，高字节在前。 / Render one RGB565 row, MSB first.
 * @param ms 启动后毫秒数 / Elapsed milliseconds
 * @param y 行号 0 到 134，越界时保持原值 / Row 0 to 134, otherwise no write
 * @param out 调用方提供的行缓冲 / Caller-owned scan line
 */
inline constexpr void RenderRow(uint32_t ms, unsigned y, uint8_t (&out)[480])
{
  if (y >= 135)
  {
    return;
  }
  if (ms > DURATION_MS)
  {
    ms = DURATION_MS;
  }
  for (unsigned x = 0; x < 240; ++x)
  {
    const bool visible = ${xrobot ? 'x < 14u + ms * 400u / DURATION_MS' : 'x * 3 * DURATION_MS <= ms * 1200'};
    uint16_t p = visible ? LOGO[240 * y + x] : ${xrobot ? 'LOGO[0]' : '0x00a2'};
    if (y >= 120 && y < 122 && x >= 30 && x < 210)
    {
      p = (x - 30) * DURATION_MS < ms * 180 ? ${xrobot ? '0x1082 : 0xc638' : '0x77f7 : 0x1a28'};
    }
    out[2 * x] = static_cast<uint8_t>(p >> 8);
    out[2 * x + 1] = static_cast<uint8_t>(p);
  }
}
}  // namespace MeterSplash
`;
}

export function mountSplashPanel(root, {download, notify}) {
  root.innerHTML = `<h2 class="card-heading"><span>${icon('image')} 开机动画</span><span class="pill">ST7789 · 240 × 135</span></h2>
    <div class="splash-preview"><canvas width="240" height="135" aria-label="开机动画预览"></canvas></div>
    <div class="card-actions">
      <input type="file" accept="image/png,image/jpeg,image/webp" hidden>
      <button class="f-btn" id="logo-upload">${icon('upload')} 上传图片</button>
      <button class="f-btn" id="logo-reset">默认图案</button>
      <button class="f-btn primary" id="logo-play">播放</button>
    </div>
    <div class="splash-controls">
      <label class="parameter-field">开机文字<input id="caption" maxlength="36"></label>
      <label class="parameter-field">背景色<input type="color" id="background"></label>
      <label class="parameter-field">图像裁剪<select id="crop"><option>完整显示</option><option>铺满裁剪</option></select></label>
      ${[['zoom','缩放',25,300,100],['dx','水平偏移',-120,120,0],['dy','垂直偏移',-68,68,0],['duration','时长 (ms)',500,5000,1200]]
        .map(([id,title,min,max,value]) => `<label class="parameter-field"><span>${title} · <output></output></span>
          <input type="range" id="${id}" min="${min}" max="${max}" value="${value}" step="${id === 'duration' ? 100 : 1}"></label>`).join('')}
    </div>
    <div class="card-actions"><button class="f-btn primary" id="logo-export">${icon('download')} 导出 boot_logo.hpp</button></div>
    <p class="card-note">RGB565 · 高字节在前。将头文件集成到固件后重新编译。</p>`
  const $ = selector => root.querySelector(selector)
  const screen = $('canvas').getContext('2d')
  const source = document.createElement('canvas')
  source.width = 240
  source.height = 135
  const ctx = source.getContext('2d', {willReadFrequently: true})
  const frame = screen.createImageData(240, 135)
  const pixels = new Uint16Array(240 * 135)
  const play = $('#logo-play'), caption = $('#caption'), file = $('input[type=file]')
  const logo = new Image()
  const exportButton = $('#logo-export')
  let image, animation, start, elapsed, duration, uploadId = 0

  function render(ms) {
    for (let i = 0; i < pixels.length; i++) {
      const x = i % 240, y = Math.floor(i / 240)
      const visible = image ? x * 3 * duration <= ms * 1200 : x < 14 + Math.floor(ms * 400 / duration)
      let p = visible ? pixels[i] : (image ? 0x00a2 : pixels[0])
      if (y >= 120 && y < 122 && x >= 30 && x < 210) {
        const filled = (x-30)*duration < ms*180
        p = image ? (filled ? 0x77f7 : 0x1a28) : (filled ? 0x1082 : 0xc638)
      }
      frame.data[i*4] = (p >> 11) * 255 / 31
      frame.data[i*4+1] = ((p >> 5) & 63) * 255 / 63
      frame.data[i*4+2] = (p & 31) * 255 / 31
      frame.data[i*4+3] = 255
    }
    screen.putImageData(frame, 0, 0)
  }
  function pause() {
    cancelAnimationFrame(animation)
    animation = null
    play.textContent = elapsed >= duration ? '播放' : '继续'
  }
  function tick(now) {
    elapsed = Math.max(0, Math.min(duration, Math.floor(now - start)))
    render(elapsed)
    if (elapsed < duration) animation = requestAnimationFrame(tick)
    else pause()
  }
  play.onclick = () => {
    if (animation != null) return pause()
    start = performance.now() - (elapsed >= duration ? 0 : elapsed)
    play.textContent = '暂停'
    animation = requestAnimationFrame(tick)
  }
  function draw() {
    exportButton.disabled = play.disabled = !image && !logo.naturalWidth
    if (play.disabled) return
    for (const el of root.querySelectorAll('input[type=range]')) el.parentElement.querySelector('output').value = el.value
    duration = elapsed = +$('#duration').value
    pause()
    ctx.fillStyle = $('#background').value
    ctx.fillRect(0, 0, 240, 135)
    ctx.save()
    ctx.translate(120 + Number($('#dx').value), 62 + Number($('#dy').value))
    const zoom = +$('#zoom').value / 100
    ctx.scale(zoom, zoom)
    if (image) {
      const scale = $('#crop').selectedIndex ? Math.max(240 / image.width, 135 / image.height)
        : Math.min(210 / image.width, (caption.value ? 76 : 100) / image.height)
      const w = image.width * scale, h = image.height * scale
      ctx.drawImage(image, -w/2, -h/2 + (caption.value ? -15 : 0), w, h)
    } else {
      // Use just the logo from the firmware's final frame. Draw the progress bar live.
      ctx.drawImage(logo, 14, 22, 212, 78, -106, caption.value ? -53 : -40, 212, 78)
    }
    ctx.restore()
    ctx.font = 'bold 19px Arial'
    ctx.textAlign = 'center'
    ctx.fillStyle = image ? '#ebfff9' : '#111312'
    ctx.fillText(caption.value,120,110,226)
    const rgba = ctx.getImageData(0,0,240,135).data
    for (let i = 0; i < pixels.length; i++) {
      pixels[i] = ((rgba[i*4] >> 3) << 11) | ((rgba[i*4+1] >> 2) << 5) | (rgba[i*4+2] >> 3)
    }
    render(duration)
  }
  $('.splash-controls').oninput = draw
  $('#logo-upload').onclick = () => file.click()
  file.onchange = async () => {
    const selected = file.files[0]
    file.value = ''
    if (!selected) return
    const id = ++uploadId
    try {
      if (!['image/png','image/jpeg','image/webp'].includes(selected.type) || selected.size > 8388608) throw new Error()
      const bitmap = await createImageBitmap(selected)
      if (id !== uploadId) return bitmap.close()
      image?.close()
      image = bitmap
      draw()
    } catch { notify('请选择 8 MB 以内的 PNG、JPG 或 WebP 图片', 'error') }
  }
  $('#logo-reset').onclick = () => {
    uploadId++
    image?.close()
    image = null
    caption.value = ''
    $('#crop').selectedIndex = 0
    $('#background').value = '#f7f3f7'
    for (const el of root.querySelectorAll('input[type=range]')) el.value = el.defaultValue
    draw()
  }
  exportButton.onclick = () => download('boot_logo.hpp', splashHeader(pixels, duration, !image))
  logo.onload = () => { if (!image) draw() }
  logo.onerror = () => notify('未能加载 XRobot 开机图案', 'error')
  logo.src = './img/xrobot.png'
  $('#logo-reset').click()
}
