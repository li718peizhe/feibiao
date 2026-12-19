#include "vision_frame.hpp"
#include "tension_modbus.hpp"
#include <cmath>
#include <cstring>

namespace dart {
namespace {
std::uint16_t ReadU16Le(const std::uint8_t *src) {
    return static_cast<std::uint16_t>(src[0]) | (static_cast<std::uint16_t>(src[1]) << 8);
}
std::uint32_t ReadU32Le(const std::uint8_t *src) {
    return static_cast<std::uint32_t>(src[0]) |
        (static_cast<std::uint32_t>(src[1]) << 8) |
        (static_cast<std::uint32_t>(src[2]) << 16) |
        (static_cast<std::uint32_t>(src[3]) << 24);
}
float ReadF32Le(const std::uint8_t *src) {
    const std::uint32_t bits = ReadU32Le(src);
    float value = 0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}
void WriteU16Le(std::uint8_t *dst, std::uint16_t value) {
    dst[0] = static_cast<std::uint8_t>(value & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
}
void WriteU32Le(std::uint8_t *dst, std::uint32_t value) {
    dst[0] = static_cast<std::uint8_t>(value & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
    dst[2] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
    dst[3] = static_cast<std::uint8_t>((value >> 24) & 0xFFu);
}
void WriteF32Le(std::uint8_t *dst, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    WriteU32Le(dst, bits);
}
}

bool DecodeVisionFrame(const std::array<std::uint8_t, kVisionFrameSize> &raw, VisionFrame &out) {
    if (raw[0] != kVisionMagic) { return false; }
    const std::uint16_t expected = ModbusCrc16(raw.data(), kVisionFrameSize - 2);
    const std::uint16_t actual = ReadU16Le(raw.data() + kVisionFrameSize - 2);
    if (expected != actual) { return false; }
    if (raw[1] > 1u) { return false; }
    if (raw[6] > 2u || raw[7] > 2u) { return false; }
    const float yaw = ReadF32Le(raw.data() + 2);
    if (!std::isfinite(yaw) || std::fabs(yaw) > kVisionYawAbsLimit) { return false; }

    VisionFrame frame{};
    frame.state = raw[1];
    frame.yaw_rad = yaw;
    frame.direction = static_cast<VisionDirection>(raw[6]);
    frame.distance_mode = static_cast<VisionDistanceMode>(raw[7]);
    frame.timestamp_ms = ReadU32Le(raw.data() + 8);
    frame.t_offset_ms = ReadU16Le(raw.data() + 12);
    out = frame;
    return true;
}

std::array<std::uint8_t, kVisionFrameSize> EncodeVisionFrame(const VisionFrame &frame) {
    std::array<std::uint8_t, kVisionFrameSize> raw{};
    raw[0] = kVisionMagic;
    raw[1] = frame.state;
    WriteF32Le(raw.data() + 2, frame.yaw_rad);
    raw[6] = static_cast<std::uint8_t>(frame.direction);
    raw[7] = static_cast<std::uint8_t>(frame.distance_mode);
    WriteU32Le(raw.data() + 8, frame.timestamp_ms);
    WriteU16Le(raw.data() + 12, frame.t_offset_ms);
    WriteU16Le(raw.data() + 14, ModbusCrc16(raw.data(), kVisionFrameSize - 2));
    return raw;
}

bool VisionTracker::OnRawFrame(const std::array<std::uint8_t, kVisionFrameSize> &raw,
                               std::uint32_t now_ms) {
    VisionFrame frame{};
    if (!DecodeVisionFrame(raw, frame)) {
        ++rx_invalid_;
        return false;
    }
    latest_ = frame;
    last_rx_ms_ = now_ms;
    ever_seen_ = true;
    ++rx_ok_;
    return true;
}

VisionSnapshot VisionTracker::Snapshot(std::uint32_t now_ms) const {
    VisionSnapshot snapshot{};
    snapshot.ever_seen = ever_seen_;
    snapshot.frame = latest_;
    snapshot.rx_ok = rx_ok_;
    snapshot.rx_invalid = rx_invalid_;
    if (!ever_seen_) { return snapshot; }
    const std::uint32_t elapsed = now_ms - last_rx_ms_;
    snapshot.online = elapsed <= kVisionTimeoutMs;
    snapshot.age_ms = elapsed > 0xFFFFu ? 0xFFFFu : static_cast<std::uint16_t>(elapsed);
    snapshot.has_target = snapshot.online && latest_.state == 1u;
    snapshot.dir_sign_mismatch = snapshot.has_target &&
        ((latest_.yaw_rad > kVisionDirDeadbandRad &&
          latest_.direction == VisionDirection::Right) ||
         (latest_.yaw_rad < -kVisionDirDeadbandRad &&
          latest_.direction == VisionDirection::Left));
    return snapshot;
}
}