#include "monitor_archive.hpp"

#include <cmath>

#include "esp_attr.h"
#include "esp_rom_crc.h"
#include "settings_store.hpp"

namespace power_meter
{
namespace
{
// The meter's 4 MiB layout leaves 240 sectors after the factory image.
// Register only that unused range. Never adopt an unrelated non-empty area.
constexpr size_t sector = 4096, base = 0x310000, bytes = 0xf0000;
constexpr size_t head_stride = 256, head_slots = 3 * sector / head_stride;
constexpr uint32_t magic = 0x32474c4d;  // MLG2
struct Header
{
  uint32_t format;
  uint32_t sequence;
  MonitorSession monitor;
  uint32_t crc;
};
struct Row
{
  uint32_t start, duration;
  float peak;
  uint32_t points, end, crc;
};
static_assert(sizeof(Header) <= head_stride && sizeof(Row) == 24);
static_assert(3 * sector + 3 * (MONITOR_CAPACITY / 170) * sector == bytes);
RTC_NOINIT_ATTR uint32_t retained[(sizeof(Header) + 3) / 4];

bool Valid(const Header& h)
{
  return h.format == magic && h.sequence &&
         h.crc == SettingsStore::ComputeCrc32(&h, offsetof(Header, crc));
}

size_t Address(MonitorInput input, uint32_t n)
{
  const size_t i = static_cast<size_t>(input) * MONITOR_CAPACITY + n - 1;
  return (3 + i / 170) * sector + (i % 170) * sizeof(Row);
}

uint32_t Checksum(const Row& row, uint32_t session, MonitorInput input, uint32_t number)
{
  return esp_rom_crc32_le(session ^ (static_cast<uint32_t>(input) << 24) ^ number,
                          reinterpret_cast<const uint8_t*>(&row), offsetof(Row, crc));
}

bool Erased(const esp_partition_t* part)
{
  uint32_t buf[128];
  for (size_t pos = 0; pos < bytes; pos += sizeof(buf))
  {
    if (esp_partition_read(part, pos, buf, sizeof(buf)) != ESP_OK) return false;
    for (auto word : buf)
      if (word != UINT32_MAX) return false;
  }
  return true;
}

Header MakeHeader(const MonitorSession& m, uint32_t sequence)
{
  Header h{magic, sequence, m, 0};
  h.crc = SettingsStore::ComputeCrc32(&h, offsetof(Header, crc));
  return h;
}
}  // namespace

void MonitorArchive::Init(PowerControl& control)
{
  failed_.store(true);
  if (esp_partition_register_external(
          nullptr, base, bytes, "meter_log", ESP_PARTITION_TYPE_DATA,
          static_cast<esp_partition_subtype_t>(0x40), &partition_) != ESP_OK)
    return;

  Header best{};
  for (size_t i = 0; i < head_slots; i++)
  {
    Header h{};
    if (esp_partition_read(partition_, i * head_stride, &h, sizeof(h)) != ESP_OK) return;
    if (Valid(h) && h.sequence > best.sequence) best = h;
  }
  if (!best.sequence)
  {
    if (!Erased(partition_) || !Save({})) return;
    failed_.store(false);
    return;
  }
  sequence_ = best.sequence;
  session_ = best.monitor.session;
  // A USB reset may preserve RTC memory. Only trust it for this exact checkpoint.
  Header recent{};
  std::memcpy(static_cast<void*>(&recent), retained, sizeof(recent));
  if (best.monitor.running && Valid(recent) && recent.sequence == sequence_ &&
      recent.monitor.session == session_ &&
      recent.monitor.samples >= best.monitor.samples)
    best = recent;

  auto& m = best.monitor;
  MonitorChannel* channels[] = {&m.power, &m.voltage, &m.current};
  const bool interrupted = m.running;
  for (unsigned i = 0; i < 3; ++i)
  {
    auto& c = *channels[i];
    const auto input = static_cast<MonitorInput>(i);
    if (c.count > MONITOR_CAPACITY) return;
    saved_[i] = c.count - (c.above ? 1U : 0U);
    if (!interrupted) continue;
    // Replay completed records written after the last durable summary.
    while (saved_[i] < MONITOR_CAPACITY)
    {
      const auto e = Load(input, saved_[i] + 1);
      if (!e.number) break;
      if (c.above)
      {
        c.over_ms -= c.active.duration_ms;
        c.over_samples -= c.active.points;
      }
      c.above = false;
      c.count = ++saved_[i];
      c.over_ms += e.duration_ms;
      c.over_samples += e.points;
      if (e.peak > c.peak) c.peak = e.peak;
      if (m.samples < c.over_samples) m.samples = c.over_samples;
    }
    if (c.above)
    {
      c.active.end_ms = c.active.start_ms + c.active.duration_ms;
      if (!Write(input, c.active)) return;
      ++saved_[i];
      c.above = false;
    }
  }
  if (interrupted)
  {
    m.running = false;
    m.interrupted = true;
    if (!Save(m)) return;
  }
  control.RestoreMonitor(m);
  failed_.store(false);
}

bool MonitorArchive::Save(const MonitorSession& m)
{
  const auto h = MakeHeader(m, sequence_ + 1);
  const auto offset = (sequence_ % head_slots) * head_stride;
  if (offset % sector == 0 &&
      esp_partition_erase_range(partition_, offset, sector) != ESP_OK)
    return false;
  if (esp_partition_write(partition_, offset, &h, sizeof(h)) != ESP_OK) return false;
  sequence_ = h.sequence;
  return true;
}

bool MonitorArchive::Write(MonitorInput input, const MonitorEvent& e)
{
  if (!e.number || e.number > MONITOR_CAPACITY || e.session != session_) return false;
  const auto offset = Address(input, e.number);
  if (offset % sector == 0 &&
      esp_partition_erase_range(partition_, offset, sector) != ESP_OK)
    return false;
  Row row{e.start_ms, e.duration_ms, e.peak, e.points, e.end_ms, 0};
  row.crc = Checksum(row, session_, input, e.number);
  return esp_partition_write(partition_, offset, &row, sizeof(row)) == ESP_OK;
}

MonitorEvent MonitorArchive::Load(MonitorInput input, uint32_t n) const
{
  Row row{};
  if (!n || n > MONITOR_CAPACITY ||
      esp_partition_read(partition_, Address(input, n), &row, sizeof(row)) != ESP_OK ||
      !row.points || !std::isfinite(row.peak) ||
      row.crc != Checksum(row, session_, input, n))
    return {};
  return {session_, n, row.start, row.duration, row.peak, row.points, row.end};
}

MonitorEvent MonitorArchive::Read(MonitorInput input, uint32_t n) const
{
  LibXR::Mutex::LockGuard lock(mutex_);
  if (!partition_ || n > saved_[static_cast<size_t>(input)]) return {};
  return Load(input, n);
}

bool MonitorArchive::Flush(const PowerControl& control, bool force, uint32_t now)
{
  LibXR::Mutex::LockGuard lock(mutex_);
  if (failed_.load()) return false;
  const auto m = control.GetSnapshot().monitor;
  const bool changed = session_ != m.session;
  if (!changed && !running_ && !m.running) return true;
  if (changed)
  {
    session_ = m.session;
    for (auto& n : saved_) n = 0;
  }
  for (unsigned i = 0; i < 3; ++i)
  {
    const auto input = static_cast<MonitorInput>(i);
    const auto& c = m.Channel(input);
    const uint32_t total = c.count - (c.above ? 1U : 0U);
    while (saved_[i] < total)
    {
      const auto e = control.GetMonitorEvent(input, saved_[i] + 1);
      if (e.number != saved_[i] + 1 || !Write(input, e))
      {
        failed_.store(true);
        return false;
      }
      ++saved_[i];
    }
  }
  if (changed || force || !m.running || now - last_save_ >= 30000U)
  {
    if (!Save(m))
    {
      failed_.store(true);
      return false;
    }
    last_save_ = now;
  }
  running_ = m.running;
  const auto h = MakeHeader(m, sequence_);
  std::memcpy(retained, &h, sizeof(h));
  return true;
}
}  // namespace power_meter
