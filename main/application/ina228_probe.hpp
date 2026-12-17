#pragma once

#include <cstdint>

#include "i2c.hpp"
#include "semaphore.hpp"

namespace power_meter
{

/// @brief 在官方驱动写寄存器前确认 Pro 板器件型号。
///        Verify the Pro sensor before the upstream constructor writes any registers.
inline bool ProbeIna228(LibXR::I2C& bus, uint16_t address)
{
  if (address < 0x40U || address > 0x4FU)
  {
    return false;
  }

  LibXR::Semaphore sem;
  LibXR::ReadOperation op(sem, 50U);
  auto matches = [&](uint8_t reg, uint16_t mask, uint16_t expected)
  {
    uint8_t bytes[2] = {};
    const auto status =
        bus.MemRead(address, reg, LibXR::RawData(bytes, sizeof(bytes)), op);
    if (status != LibXR::ErrorCode::OK)
    {
      return false;
    }
    const uint16_t value = (static_cast<uint16_t>(bytes[0]) << 8) | bytes[1];
    return (value & mask) == expected;
  };
  return matches(0x3EU, 0xFFFFU, 0x5449U) && matches(0x3FU, 0xFFF0U, 0x2280U);
}

}  // namespace power_meter
