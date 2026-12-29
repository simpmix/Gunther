#pragma once

#include "gunther/common/types.h"

#include <mutex>

namespace gunther {

// Standard Orbis ScePadButtonDataOffset flags
namespace PadButton {
constexpr u32 L3        = 1u << 1;
constexpr u32 R3        = 1u << 2;
constexpr u32 Options   = 1u << 3;
constexpr u32 Up        = 1u << 4;
constexpr u32 Right     = 1u << 5;
constexpr u32 Down      = 1u << 6;
constexpr u32 Left      = 1u << 7;
constexpr u32 L2        = 1u << 8;
constexpr u32 R2        = 1u << 9;
constexpr u32 L1        = 1u << 10;
constexpr u32 R1        = 1u << 11;
constexpr u32 Triangle  = 1u << 12;
constexpr u32 Circle    = 1u << 13;
constexpr u32 Cross     = 1u << 14;
constexpr u32 Square    = 1u << 15;
constexpr u32 TouchPad  = 1u << 20;
constexpr u32 Intercepted = 1u << 31;
} // namespace PadButton

struct PadLightBar {
    u8 r = 0;
    u8 g = 96;
    u8 b = 255;
};

struct PadVibration {
    u8 largeMotor = 0; // Low-frequency heavy rumble (0..255)
    u8 smallMotor = 0; // High-frequency light rumble (0..255)
};

struct PadSnapshot {
    u32 buttons = 0;
    u8 leftStickX = 128;   // 0=left, 128=center, 255=right
    u8 leftStickY = 128;   // 0=up, 128=center, 255=down
    u8 rightStickX = 128;
    u8 rightStickY = 128;
    u8 l2Analog = 0;       // 0..255
    u8 r2Analog = 0;       // 0..255
    bool touchActive = false;
    u16 touchX = 0;        // 0..1919
    u16 touchY = 0;        // 0..942
    bool connected = true;
    u64 timestampUs = 0;
    PadLightBar lightBar{};
    PadVibration vibration{};
    f32 accelX = 0.0f;
    f32 accelY = 0.0f;
    f32 accelZ = 9.81f;
    f32 gyroX = 0.0f;
    f32 gyroY = 0.0f;
    f32 gyroZ = 0.0f;
};

class PadState {
public:
    void setButtons(u32 buttons);
    void setButton(u32 mask, bool pressed);
    void setLeftStick(u8 x, u8 y);
    void setRightStick(u8 x, u8 y);
    void setTriggers(u8 l2, u8 r2);
    void setTouch(bool active, u16 x, u16 y);
    void setConnected(bool connected);
    void setLightBar(u8 r, u8 g, u8 b);
    void resetLightBar();
    void setVibration(u8 largeMotor, u8 smallMotor);
    void setMotion(f32 ax, f32 ay, f32 az, f32 gx, f32 gy, f32 gz);

    PadSnapshot snapshot() const;
    PadLightBar lightBar() const;
    PadVibration vibration() const;
    void reset();

private:
    mutable std::mutex mutex_;
    PadSnapshot state_{};
};

} // namespace gunther
