// USB CDC 低优先级通信端口：解复用 DartStudio 协议并管理文本 OnMonitor 会话切换。
#pragma once
#include "host_protocol.hpp"
#include "tension_port.hpp"
#include "tunable_params.hpp"
#include "mutex.hpp"
#include "semaphore.hpp"
#include "thread.hpp"
#include "uart.hpp"
#include <array>
#include <atomic>
#include <cstdint>

namespace dart {
class HostPort {
public:
    HostPort(TunableParamStore &params, TensionPort &tension);

    // 控制线程每拍调用：更新最新遥测快照与写参安全门控。
    void PublishSnapshot(const TelemetryFastPayload &fast,
                         const TelemetryEventPayload &event,
                         const ParamWriteGate &gate);

    // 10 ms 安全点加锁尝试双缓冲切换，若发生版本更新则拷出最新 RuntimeParams 与拉力目标序号。
    bool CommitParams(const ParamWriteGate &gate, RuntimeParams &out,
                      std::uint32_t &version_out, std::uint32_t &tension_seq_out);

    // OnMonitor 调用：当且仅当二进制会话活跃且请求静音文本时返回 true。
    bool MuteTextMonitor() const { return mute_text_.load(std::memory_order_relaxed); }
    bool ActuatorSessionActive() const { return actuator_active_.load(); }
    bool PollActuatorCmd(ActuatorCmdPayload &cmd, std::uint8_t &seq, bool &release_all);
    void PublishActuatorAck(const ActuatorAckPayload &ack);
    // 加锁返回最近视觉快照，供控制线程放入 safety_flags 与 OnMonitor 显示。
    VisionSnapshot GetVisionSnapshot(std::uint32_t now_ms);

private:
    static void ThreadMain(HostPort *self);
    void HandleStudioFrame(const StudioFrame &frame, std::uint32_t now_ms);
    void SendFrame(HostMsgType type, const std::uint8_t *payload, std::size_t len);
    void SendRs485Status(const Rs485CfgStatusPayload &report);

    TunableParamStore &params_;
    TensionPort &tension_;
    LibXR::Mutex param_mutex_;
    LibXR::Mutex snapshot_mutex_;
    LibXR::Mutex actuator_mutex_;
    LibXR::Mutex vision_mutex_;
    VisionTracker vision_tracker_{};
    ActuatorCmdPayload actuator_cmd_{};
    ActuatorAckPayload actuator_ack_{};
    bool actuator_pending_ = false, actuator_release_ = false, actuator_ack_pending_ = false;
    std::uint8_t actuator_seq_ = 0;
    std::atomic<bool> actuator_active_{false};
    TelemetryFastPayload fast_snapshot_{};
    TelemetryEventPayload event_snapshot_{};
    ParamWriteGate gate_snapshot_{};
    std::uint16_t last_event_shot_ = 0;

    std::atomic<bool> mute_text_{false};
    bool session_active_ = false;
    bool mute_requested_ = false;
    std::uint8_t telem_hz_ = 50;
    std::uint8_t tx_seq_ = 0;
    std::uint32_t last_heartbeat_ms_ = 0;
    std::uint32_t last_fast_tx_ms_ = 0;
    std::uint32_t last_event_tx_ms_ = 0;
    std::uint32_t last_vision_tx_ms_ = 0;
    std::uint32_t last_sent_vision_ok_ = 0;
    std::uint16_t tx_drops_ = 0;

    HostFrameParser parser_{};
    LibXR::Semaphore rx_sem_{0}, tx_sem_{0};
    LibXR::ReadOperation rx_op_;
    LibXR::WriteOperation tx_op_;
    LibXR::Thread thread_;
};
}
