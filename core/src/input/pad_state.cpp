#include "gunther/input/pad_state.h"

#include <chrono>

namespace gunther {

namespace {
u64 nowUs() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}
} // namespace

void PadState::setButtons(u32 buttons) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.buttons = buttons;
    state_.timestampUs = nowUs();
}

void PadState::setButton(u32 mask, bool pressed) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (pressed) state_.buttons |= mask;
    else state_.buttons &= ~mask;
    state_.timestampUs = nowUs();
}

void PadState::setLeftStick(u8 x, u8 y) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.leftStickX = x;
    state_.leftStickY = y;
    state_.timestampUs = nowUs();
}

void PadState::setRightStick(u8 x, u8 y) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.rightStickX = x;
    state_.rightStickY = y;
    state_.timestampUs = nowUs();
}

void PadState::setTriggers(u8 l2, u8 r2) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.l2Analog = l2;
    state_.r2Analog = r2;
    if (l2 > 32) state_.buttons |= PadButton::L2;
    else state_.buttons &= ~PadButton::L2;
    if (r2 > 32) state_.buttons |= PadButton::R2;
    else state_.buttons &= ~PadButton::R2;
    state_.timestampUs = nowUs();
}

void PadState::setTouch(bool active, u16 x, u16 y) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.touchActive = active;
    state_.touchX = x > 1919 ? 1919 : x;
    state_.touchY = y > 942 ? 942 : y;
    if (active) state_.buttons |= PadButton::TouchPad;
    else state_.buttons &= ~PadButton::TouchPad;
    state_.timestampUs = nowUs();
}

void PadState::setConnected(bool connected) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.connected = connected;
}

void PadState::setLightBar(u8 r, u8 g, u8 b) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.lightBar = PadLightBar{r, g, b};
}

void PadState::resetLightBar() {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.lightBar = PadLightBar{0, 96, 255};
}

void PadState::setVibration(u8 largeMotor, u8 smallMotor) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.vibration = PadVibration{largeMotor, smallMotor};
}

void PadState::setMotion(f32 ax, f32 ay, f32 az, f32 gx, f32 gy, f32 gz) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_.accelX = ax;
    state_.accelY = ay;
    state_.accelZ = az;
    state_.gyroX = gx;
    state_.gyroY = gy;
    state_.gyroZ = gz;
    state_.timestampUs = nowUs();
}

PadSnapshot PadState::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    PadSnapshot copy = state_;
    copy.timestampUs = nowUs();
    return copy;
}

PadLightBar PadState::lightBar() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_.lightBar;
}

PadVibration PadState::vibration() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_.vibration;
}

void PadState::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    state_ = PadSnapshot{};
}

} // namespace gunther
