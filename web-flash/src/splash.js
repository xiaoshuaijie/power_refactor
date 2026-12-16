const $ = id => document.getElementById(id);
const screen = $('screen').getContext('2d');
const source = document.createElement('canvas');
source.width = 240;
source.height = 135;
const ctx = source.getContext('2d', {willReadFrequently: true});
const pixels = new Uint16Array(240 * 135);
const frame = screen.createImageData(240,135);
let animation;

function drawLogo(image) {
  ctx.fillStyle = '#071517';
  ctx.fillRect(0, 0, 240, 135);
  if (image) {
    const scale = Math.min(210 / image.width, 100 / image.height);
    const w = Math.round(image.width * scale), h = Math.round(image.height * scale);
    ctx.drawImage(image, (240-w)>>1, (124-h)>>1, w, h);
  } else {
    ctx.strokeStyle = '#77ffbb';
    ctx.lineWidth = 3;
    ctx.lineJoin = 'round';
    ctx.beginPath();
    for (const [x,y] of [[84,44],[105,44],[114,24],[124,56],[132,36],[137,44],[156,44]]) ctx.lineTo(x,y);
    ctx.stroke();
    ctx.fillStyle = '#ebfff9';
    ctx.font = 'bold 19px Arial';
    ctx.textAlign = 'center';
    ctx.fillText('POWER SAMPLE',120,85);
  }
  const rgba = ctx.getImageData(0,0,240,135).data;
  for (let i = 0; i < pixels.length; i++) {
    pixels[i] = ((rgba[i*4] >> 3) << 11) | ((rgba[i*4+1] >> 2) << 5) | (rgba[i*4+2] >> 3);
  }
  play();
}

function play() {
  cancelAnimationFrame(animation);
  const start = performance.now();
  function tick(now) {
    const ms = Math.min(1200, Math.max(0, Math.floor(now - start)));
    for (let i = 0; i < pixels.length; i++) {
      const x = i % 240, y = Math.floor(i / 240);
      let p = x * 3 <= ms ? pixels[i] : 0x00a2;
      if (y >= 120 && y < 122 && x >= 30 && x < 210) p = (x-30)*1200 < ms*180 ? 0x77f7 : 0x1a28;
      frame.data[i*4] = (p >> 11) * 255 / 31;
      frame.data[i*4+1] = ((p >> 5) & 63) * 255 / 63;
      frame.data[i*4+2] = (p & 31) * 255 / 31;
      frame.data[i*4+3] = 255;
    }
    screen.putImageData(frame,0,0);
    if (ms < 1200) animation = requestAnimationFrame(tick);
  }
  animation = requestAnimationFrame(tick);
}
$('play').onclick = play;
$('upload').onclick = () => $('logo').click();
$('logo').onchange = async event => {
  const file = event.target.files[0];
  if (!file) return;
  event.target.value = '';
  try {
    if (!['image/png','image/jpeg'].includes(file.type) || file.size > 8 * 1024 * 1024) throw new Error();
    const bitmap = await createImageBitmap(file);
    drawLogo(bitmap);
    bitmap.close();
    $('logoStatus').textContent = '已载入标志。导出后需集成并重新编译。';
  } catch {
    $('logoStatus').textContent = '无法读取，请选用 8 MB 以内的 PNG 或 JPG。';
  }
};
export function header(data) {
  const lines = [];
  for (let i = 0; i < data.length; i += 16) {
    lines.push('  ' + Array.from(data.slice(i,i+16), p => '0x' + p.toString(16).padStart(4,'0')).join(', ') + ',');
  }
  return `#pragma once
#include <cstdint>
namespace MeterSplash {
inline constexpr uint32_t DurationMs = 1200;
inline constexpr uint16_t Logo[240 * 135] = {
${lines.join('\n')}
};
// Write one complete ST7789 scan line, most significant byte first.
inline void RenderRow(uint32_t ms, unsigned y, uint8_t (&out)[480]) {
  if (y >= 135) return;
  if (ms > DurationMs) ms = DurationMs;
  for (unsigned x = 0; x < 240; ++x) {
    uint16_t p = x * 3 <= ms ? Logo[240 * y + x] : 0x00a2;
    if (y >= 120 && y < 122 && x >= 30 && x < 210)
      p = (x - 30) * DurationMs < ms * 180 ? 0x77f7 : 0x1a28;
    out[2*x] = static_cast<uint8_t>(p >> 8);
    out[2*x+1] = static_cast<uint8_t>(p);
  }
}
}
`;
}
$('export').onclick = () => {
  const link = document.createElement('a');
  link.href = URL.createObjectURL(new Blob([header(pixels)], {type:'text/plain'}));
  link.download = 'boot_logo.hpp';
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href),10000);
};
drawLogo();
