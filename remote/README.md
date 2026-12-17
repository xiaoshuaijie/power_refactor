# Power Meter ESP-NOW v1 Remote Firmware (`remote/`)

Standalone ESP-IDF v5.5.2 + LibXR v2.0.1 ESP32-C3 remote controller firmware sharing the fixed-width encrypted ESP-NOW v1 protocol (`main/application/comms/espnow_protocol.hpp`).

## Operating Modes (Kconfig)

1. **Portable Button Remote (`CONFIG_PM_REMOTE_MODE_PORTABLE=y`)**
   - Deep-sleeps between presses and wakes on active-low RTC GPIO button press (`GPIO2`=OFF, `GPIO3`=ON, `GPIO4`=PAIR).
   - OFF button strictly overrides ON.
   - Each press sends ON once. If its receipt is lost, subsequent frames only query the same request ID with a fresh transport sequence. If ON itself was lost, press again. OFF can be retransmitted.
   - Update the portable remote together with the meter. Older portable firmware assigns a new request ID to each ON retry.
   - Persists monotonic `seq` in RTC memory across deep sleep and checkpoints to NVS to satisfy host replay protection.
   - Displays authoritative host `STATUS_ACK` receipt on status LED (`GPIO8`):
     - Solid 400 ms: host confirmed output **ON**
     - 2 short blinks: host confirmed output **OFF**
     - 3 medium blinks: host rejected command or fault latched
     - 4 rapid blinks: link timeout / no receipt

2. **Always-On E-Stop Remote (`CONFIG_PM_REMOTE_MODE_ESTOP=y`)**
   - Stays awake continuously under `ESP32Watchdog`.
   - Transmits periodic encrypted `HEARTBEAT` frames (`CONFIG_PM_REMOTE_HEARTBEAT_MS`, default 250 ms) to renew the host safety lease (`CONFIG_PM_REMOTE_LEASE_MS`, default 1500 ms).
   - Pressing E-Stop (`GPIO2`, optional NC switch via `CONFIG_PM_REMOTE_ESTOP_ACTIVE_HIGH`) immediately transmits a 3-frame `ESTOP` burst; releasing E-Stop **never** re-enables host output.
   - After a stop, release the switch and wait for a fresh heartbeat. Clear the latch locally on the meter before issuing a new ON command.
   - Supervises bidirectional `STATUS_ACK` liveness and flashes rapid link-loss warning on `GPIO8` if host link is lost.

## Build Commands

```powershell
# Portable Button Remote
idf.py -C remote -B remote/build/portable -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.portable.defaults" build

# Always-On E-Stop Remote
idf.py -C remote -B remote/build/estop -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.estop.defaults" build
```

## Pairing

1. Enable pairing on the host power meter (local UI or USB `wifi pair` command).
2. On Portable remote, press `BTN_PAIR` (`GPIO4`); on Always-On E-Stop remote, hold `BTN_PAIR` (`GPIO4`) for 1.5 s.
3. Both sides exchange a random `session_id` and 16-byte `LMK`, switch to encrypted unicast ESP-NOW v1, and persist credentials in NVS.
