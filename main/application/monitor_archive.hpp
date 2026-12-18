#pragma once

#include "esp_partition.h"
#include "mutex.hpp"
#include "power_control.hpp"

namespace power_meter
{
// Keep the flash journal outside the real-time task. The 64-slot rings handle
// concurrent reads and buffer events until this low-priority writer catches up.
class MonitorArchive
{
 public:
  void Init(PowerControl& control);
  bool Flush(const PowerControl& control, bool force, uint32_t now);
  MonitorEvent Read(MonitorInput input, uint32_t number) const;
  bool Failed() const { return failed_.load(); }

 private:
  bool Save(const MonitorSession& m);
  bool Write(MonitorInput input, const MonitorEvent& event);
  MonitorEvent Load(MonitorInput input, uint32_t number) const;
  mutable LibXR::Mutex mutex_{};
  const esp_partition_t* partition_ = nullptr;
  uint32_t sequence_ = 0, session_ = 0, last_save_ = 0;
  uint32_t saved_[3]{};
  bool running_ = false;
  std::atomic<bool> failed_{false};
};
}  // namespace power_meter
