#pragma once

/// @brief 遥控器固件入口（根据 Kconfig 运行便携按键版或常在线急停版）。
///        Remote firmware entry point (Portable Button or Always-On E-Stop via Kconfig).
[[noreturn]] void RemoteAppMain();
