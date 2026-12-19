// 视觉 16 B 上行帧（0xA5）的纯逻辑编解码与只读跟踪；不依赖 LibXR/HAL/FreeRTOS。
#pragma once
#include "dart_params.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace dart {
constexpr std::uint8_t kVisionMagic = 0xA5;
constexpr std::size_t kVisionFrameSize = 16;
// 电控按 C 板本地时钟判定视觉离线；视觉 always 模式每帧都发，30 FPS 下 200 ms 约丢 6 帧。
constexpr std::uint32_t kVisionTimeoutMs = 200;
constexpr float kVisionYawAbsLimit = static_cast<float>(kPi) + 1e-4f;
constexpr float kVisionDirDeadbandRad = static_cast<float>(Radians(2.0));

enum class VisionDirection : std::uint8_t { Center = 0, Left = 1, Right = 2 };
enum class VisionDistanceMode : std::uint8_t { Normal = 0, Near = 1, Far = 2 };

struct VisionFrame {
    std::uint8_t state = 0;
    float yaw_rad = 0.0f;
    VisionDirection direction = VisionDirection::Center;
    VisionDistanceMode distance_mode = VisionDistanceMode::Normal;
    std::uint32_t timestamp_ms = 0;
    std::uint16_t t_offset_ms = 0;
};

struct VisionSnapshot {
    bool online = false;
    bool ever_seen = false;
    bool has_target = false;
    bool dir_sign_mismatch = false;
    VisionFrame frame{};
    std::uint16_t age_ms = 0xFFFFu;
    std::uint32_t rx_ok = 0;
    std::uint32_t rx_invalid = 0;
};

// 校验帧头、CRC16-Modbus 与字段边界；失败不改写 out 并返回 false。
bool DecodeVisionFrame(const std::array<std::uint8_t, kVisionFrameSize> &raw, VisionFrame &out);
// 编码 16 B 帧（主机测试与台架工具用），与 DecodeVisionFrame 往返一致。
std::array<std::uint8_t, kVisionFrameSize> EncodeVisionFrame(const VisionFrame &frame);

// 最近一帧缓存：合法帧续命，非法帧只计 rx_invalid、不刷新在线。
class VisionTracker {
public:
    bool OnRawFrame(const std::array<std::uint8_t, kVisionFrameSize> &raw, std::uint32_t now_ms);
    VisionSnapshot Snapshot(std::uint32_t now_ms) const;
private:
    VisionFrame latest_{};
    std::uint32_t last_rx_ms_ = 0;
    std::uint32_t rx_ok_ = 0;
    std::uint32_t rx_invalid_ = 0;
    bool ever_seen_ = false;
};
}