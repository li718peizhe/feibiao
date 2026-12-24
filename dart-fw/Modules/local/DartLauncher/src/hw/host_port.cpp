#include "host_port.hpp"
#include "timebase.hpp"
#include <algorithm>
#include <array>

namespace dart {
namespace {
constexpr std::uint32_t kHostPollMs = 10;
constexpr std::uint32_t kHostHeartbeatTimeoutMs = 3000;
constexpr std::uint32_t kHostIoTimeoutMs = 15;
constexpr std::size_t kHostThreadStackBytes = 2048;
// 视觉诊断：100 ms 心跳，收到新帧时最快 50 ms 一帧（最高 20 Hz）。
constexpr std::uint32_t kVisionHeartbeatMs = 100;
constexpr std::uint32_t kVisionMinGapMs = 50;

std::uint8_t InstalledMask() {
    std::uint8_t mask = 0;
    if constexpr (kSliderInstalled) { mask |= (1u << 0); }
    if constexpr (kPitchInstalled) { mask |= (1u << 1); }
    if constexpr (kYawInstalled) { mask |= (1u << 2); }
    if constexpr (kArmInstalled) { mask |= (1u << 3); }
    if constexpr (kCrankInstalled) { mask |= (1u << 4); }
    if constexpr (kMagnetInstalled) { mask |= (1u << 5); }
    return mask;
}
}

HostPort::HostPort(TunableParamStore &params, TensionPort &tension)
    : params_(params), tension_(tension), rx_op_(rx_sem_, kHostIoTimeoutMs), tx_op_(tx_sem_, kHostIoTimeoutMs) {
    thread_.Create(this, ThreadMain, "dart_host", kHostThreadStackBytes, LibXR::Thread::Priority::LOW);
}

void HostPort::PublishSnapshot(const TelemetryFastPayload &fast,
                               const TelemetryEventPayload &event,
                               const ParamWriteGate &gate) {
    LibXR::Mutex::LockGuard lock(snapshot_mutex_);
    fast_snapshot_ = fast;
    event_snapshot_ = event;
    gate_snapshot_ = gate;
}

bool HostPort::CommitParams(const ParamWriteGate &gate, RuntimeParams &out,
                            std::uint32_t &version_out, std::uint32_t &tension_seq_out) {
    LibXR::Mutex::LockGuard lock(param_mutex_);
    if (params_.CommitSwap(gate) || params_.ActiveVersion() != version_out) {
        out = params_.Active();
        version_out = params_.ActiveVersion();
        tension_seq_out = params_.ActiveTensionSeq();
        return true;
    }
    return false;
}

void HostPort::SendFrame(HostMsgType type, const std::uint8_t *payload, std::size_t len) {
    if (!LibXR::STDIO::write_) { return; }
    std::array<std::uint8_t, kStudioMaxFrameSize> frame{};
    const std::size_t n = BuildStudioFrame(type, tx_seq_++, payload, len, frame.data(), frame.size());
    if (n == 0) { return; }
    if ((*LibXR::STDIO::write_)({frame.data(), n}, tx_op_) != LibXR::ErrorCode::OK) {
        if (tx_drops_ < 0xFFFFu) { ++tx_drops_; }
    }
}
bool HostPort::PollActuatorCmd(ActuatorCmdPayload &cmd, std::uint8_t &seq, bool &release_all) {
    LibXR::Mutex::LockGuard lock(actuator_mutex_);
    if (!actuator_pending_ && !actuator_release_) { return false; }
    cmd = actuator_cmd_; seq = actuator_seq_; release_all = actuator_release_;
    actuator_pending_ = false; actuator_release_ = false; return true;
}
void HostPort::PublishActuatorAck(const ActuatorAckPayload &ack) {
    LibXR::Mutex::LockGuard lock(actuator_mutex_);
    actuator_ack_ = ack; actuator_ack_pending_ = true;
}

VisionSnapshot HostPort::GetVisionSnapshot(std::uint32_t now_ms) {
    LibXR::Mutex::LockGuard lock(vision_mutex_);
    return vision_tracker_.Snapshot(now_ms);
}

void HostPort::SendRs485Status(const Rs485CfgStatusPayload &report) {
    std::array<std::uint8_t, 32> buf{};
    const std::size_t n = EncodeRs485CfgStatus(report, buf.data(), buf.size());
    if (n > 0) {
        SendFrame(HostMsgType::Rs485CfgStatus, buf.data(), n);
    }
}

void HostPort::HandleStudioFrame(const StudioFrame &frame, std::uint32_t now_ms) {
    switch (frame.type) {
    case HostMsgType::ActuatorCmd: {
        ActuatorCmdPayload cmd{};
        if (!DecodeActuatorCmd(frame.payload.data(), frame.len, cmd)) { break; }
        LibXR::Mutex::LockGuard lock(actuator_mutex_);
        if (!actuator_release_) { actuator_cmd_ = cmd; actuator_seq_ = frame.seq; actuator_pending_ = true; }
        break;
    }
    case HostMsgType::ActuatorReleaseAll: {
        if (frame.len != 0) { break; }
        LibXR::Mutex::LockGuard lock(actuator_mutex_);
        actuator_release_ = true; actuator_pending_ = false; actuator_seq_ = frame.seq; break;
    }
    case HostMsgType::HelloHeartbeat: {
        HelloHeartbeatPayload hp{};
        if (!DecodeHelloHeartbeat(frame.payload.data(), frame.len, hp)) { return; }
        last_heartbeat_ms_ = now_ms;
        actuator_active_.store(hp.telem_hz != 0);
        if (hp.telem_hz == 0) {
            LibXR::Mutex::LockGuard lock(actuator_mutex_);
            actuator_release_ = true; actuator_pending_ = false; actuator_seq_ = 0;
            session_active_ = false;
            mute_requested_ = false;
            mute_text_.store(false, std::memory_order_relaxed);
        } else {
            telem_hz_ = hp.telem_hz == 10 || hp.telem_hz == 20 || hp.telem_hz == 50 || hp.telem_hz == 100
                ? hp.telem_hz : 50;
            session_active_ = true;
            mute_requested_ = (hp.flags & 0x01u) != 0;
            mute_text_.store(mute_requested_, std::memory_order_relaxed);
        }
        HelloAckPayload ack{};
        ack.proto_ver = kStudioVersion;
        ack.installed_mask = InstalledMask();
        ack.telem_hz = session_active_ ? telem_hz_ : 0;
        ack.param_schema_hash = params_.SchemaHash();
        std::array<std::uint8_t, 8> buf{};
        const std::size_t n = EncodeHelloAck(ack, buf.data(), buf.size());
        SendFrame(HostMsgType::HelloAck, buf.data(), n);
        break;
    }
    case HostMsgType::ParamList: {
        const std::size_t total = params_.Count();
        const ParamDesc *descs = params_.Descriptors();
        std::array<float, 64> cur_vals{};
        {
            LibXR::Mutex::LockGuard lock(param_mutex_);
            for (std::size_t i = 0; i < total && i < cur_vals.size(); ++i) {
                params_.GetParam(static_cast<std::uint16_t>(descs[i].id), cur_vals[i], true);
            }
        }
        for (std::size_t i = 0; i < total && i < cur_vals.size(); ++i) {
            std::array<std::uint8_t, 46> buf{};
            const std::size_t n = EncodeParamInfo(
                static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(total),
                static_cast<std::uint16_t>(descs[i].id), descs[i].clamp_on_oob ? 1 : 0,
                descs[i].min_val, descs[i].max_val, descs[i].default_val, cur_vals[i],
                descs[i].name, buf.data(), buf.size());
            SendFrame(HostMsgType::ParamInfo, buf.data(), n);
            LibXR::Thread::Sleep(2);
        }
        break;
    }
    case HostMsgType::ParamGet: {
        std::uint16_t id = 0;
        if (!DecodeParamId(frame.payload.data(), frame.len, id)) { return; }
        float val = 0;
        ParamAckStatus st = ParamAckStatus::UnknownParam;
        {
            LibXR::Mutex::LockGuard lock(param_mutex_);
            st = params_.GetParam(id, val, false)
                ? ParamAckStatus::Ok : ParamAckStatus::UnknownParam;
        }
        std::array<std::uint8_t, 7> buf{};
        const std::size_t n = EncodeParamAck(id, val, st, buf.data(), buf.size());
        SendFrame(HostMsgType::ParamAck, buf.data(), n);
        break;
    }
    case HostMsgType::ParamSet: {
        std::uint16_t id = 0;
        float val = 0;
        if (!DecodeParamSet(frame.payload.data(), frame.len, id, val)) { return; }
        ParamWriteGate gate{};
        {
            LibXR::Mutex::LockGuard lock(snapshot_mutex_);
            gate = gate_snapshot_;
        }
        float actual = 0;
        ParamAckStatus st = ParamAckStatus::Ok;
        {
            LibXR::Mutex::LockGuard lock(param_mutex_);
            st = params_.SetParam(id, val, gate, actual);
        }
        std::array<std::uint8_t, 7> buf{};
        const std::size_t n = EncodeParamAck(id, actual, st, buf.data(), buf.size());
        SendFrame(HostMsgType::ParamAck, buf.data(), n);
        break;
    }
    case HostMsgType::ParamReset: {
        ParamWriteGate gate{};
        {
            LibXR::Mutex::LockGuard lock(snapshot_mutex_);
            gate = gate_snapshot_;
        }
        ParamAckStatus st = ParamAckStatus::Ok;
        {
            LibXR::Mutex::LockGuard lock(param_mutex_);
            st = params_.ResetAll(gate);
        }
        std::array<std::uint8_t, 7> buf{};
        const std::size_t n = EncodeParamAck(0, 0.0f, st, buf.data(), buf.size());
        SendFrame(HostMsgType::ParamAck, buf.data(), n);
        break;
    }
    case HostMsgType::Rs485CfgRead: {
        ParamWriteGate gate{};
        {
            LibXR::Mutex::LockGuard lock(snapshot_mutex_);
            gate = gate_snapshot_;
        }
        const bool allowed = gate.mode == Mode::Powerless ||
                             (!gate.busy && !gate.homing && !gate.cocking &&
                              !gate.decocking && !gate.match_override);
        if (!allowed) {
            Rs485CfgStatusPayload err{};
            err.status = Rs485CfgStatusCode::ForbiddenState;
            err.active_baud_code = tension_.ActiveBaudCode();
            err.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485CfgRead);
            SendRs485Status(err);
        } else if (!tension_.RequestConfigRead()) {
            Rs485CfgStatusPayload err{};
            err.status = Rs485CfgStatusCode::Busy;
            err.active_baud_code = tension_.ActiveBaudCode();
            err.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485CfgRead);
            SendRs485Status(err);
        }
        break;
    }
    case HostMsgType::Rs485CfgWrite: {
        Rs485CfgWritePayload req{};
        if (!DecodeRs485CfgWrite(frame.payload.data(), frame.len, req) || !IsValidRs485CfgWrite(req)) {
            Rs485CfgStatusPayload err{};
            err.status = Rs485CfgStatusCode::InvalidArg;
            err.active_baud_code = tension_.ActiveBaudCode();
            err.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485CfgWrite);
            SendRs485Status(err);
            break;
        }
        ParamWriteGate gate{};
        {
            LibXR::Mutex::LockGuard lock(snapshot_mutex_);
            gate = gate_snapshot_;
        }
        const bool allowed = gate.mode == Mode::Powerless && !gate.busy && !gate.homing &&
                             !gate.cocking && !gate.decocking && !gate.match_override &&
                             !gate.slider_must_hold;
        if (!allowed) {
            Rs485CfgStatusPayload err{};
            err.status = Rs485CfgStatusCode::ForbiddenState;
            err.active_baud_code = tension_.ActiveBaudCode();
            err.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485CfgWrite);
            SendRs485Status(err);
        } else if (!tension_.RequestConfigWrite(req)) {
            Rs485CfgStatusPayload err{};
            err.status = Rs485CfgStatusCode::Busy;
            err.active_baud_code = tension_.ActiveBaudCode();
            err.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485CfgWrite);
            SendRs485Status(err);
        }
        break;
    }
    case HostMsgType::Rs485BaudMigrate: {
        Rs485BaudMigratePayload req{};
        if (!DecodeRs485BaudMigrate(frame.payload.data(), frame.len, req) || req.target_baud_code > 5u) {
            Rs485CfgStatusPayload err{};
            err.status = Rs485CfgStatusCode::InvalidArg;
            err.active_baud_code = tension_.ActiveBaudCode();
            err.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485BaudMigrate);
            SendRs485Status(err);
            break;
        }
        ParamWriteGate gate{};
        {
            LibXR::Mutex::LockGuard lock(snapshot_mutex_);
            gate = gate_snapshot_;
        }
        const bool allowed = gate.mode == Mode::Powerless && !gate.busy && !gate.homing &&
                             !gate.cocking && !gate.decocking && !gate.match_override &&
                             !gate.slider_must_hold;
        if (!allowed) {
            Rs485CfgStatusPayload err{};
            err.status = Rs485CfgStatusCode::ForbiddenState;
            err.active_baud_code = tension_.ActiveBaudCode();
            err.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485BaudMigrate);
            SendRs485Status(err);
        } else if (!tension_.RequestBaudMigrate(req.target_baud_code)) {
            Rs485CfgStatusPayload err{};
            err.status = Rs485CfgStatusCode::Busy;
            err.active_baud_code = tension_.ActiveBaudCode();
            err.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485BaudMigrate);
            SendRs485Status(err);
        }
        break;
    }
    default:
        break;
    }
}

void HostPort::ThreadMain(HostPort *self) {
    std::array<std::uint8_t, 64> rx_buf{};
    StudioFrame studio_frame{};
    VisionFrameRaw vision_frame{};
    auto wake = LibXR::Timebase::GetMilliseconds();

    while (true) {
        const std::uint32_t now_ms = LibXR::Timebase::GetMilliseconds();

        if (LibXR::STDIO::read_) {
            const std::size_t avail = LibXR::STDIO::read_->Size();
            if (avail > 0) {
                const std::size_t to_read = std::min(avail, rx_buf.size());
                if ((*LibXR::STDIO::read_)({rx_buf.data(), to_read}, self->rx_op_) == LibXR::ErrorCode::OK) {
                    for (std::size_t i = 0; i < to_read; ++i) {
                        const auto res = self->parser_.FeedByte(rx_buf[i], studio_frame, vision_frame);
                        if (res == HostFrameParser::Result::Studio) {
                            self->HandleStudioFrame(studio_frame, now_ms);
                        } else if (res == HostFrameParser::Result::Vision) {
                            LibXR::Mutex::LockGuard lock(self->vision_mutex_);
                            self->vision_tracker_.OnRawFrame(vision_frame.bytes, now_ms);
                        }
                    }
                }
            }
        }

        if (self->session_active_ &&
            static_cast<std::uint32_t>(now_ms - self->last_heartbeat_ms_) > kHostHeartbeatTimeoutMs) {
            self->session_active_ = false;
            self->actuator_active_.store(false);
            {
                LibXR::Mutex::LockGuard lock(self->actuator_mutex_);
                self->actuator_release_ = true; self->actuator_pending_ = false; self->actuator_seq_ = 0;
            }
            self->mute_requested_ = false;
            self->mute_text_.store(false, std::memory_order_relaxed);
        }

        Rs485CfgStatusPayload rs485_report{};
        ActuatorAckPayload actuator_ack{};
        bool send_actuator_ack = false;
        {
            LibXR::Mutex::LockGuard lock(self->actuator_mutex_);
            send_actuator_ack = self->actuator_ack_pending_;
            actuator_ack = self->actuator_ack_; self->actuator_ack_pending_ = false;
        }
        if (send_actuator_ack) {
            std::array<std::uint8_t, 10> buf{};
            const auto n = EncodeActuatorAck(actuator_ack, buf.data(), buf.size());
            self->SendFrame(HostMsgType::ActuatorAck, buf.data(), n);
        }
        if (self->tension_.PollConfigResult(rs485_report)) {
            self->SendRs485Status(rs485_report);
        }

        if (self->session_active_) {
            TelemetryFastPayload fast{};
            TelemetryEventPayload event{};
            {
                LibXR::Mutex::LockGuard lock(self->snapshot_mutex_);
                fast = self->fast_snapshot_;
                event = self->event_snapshot_;
            }

            const std::uint32_t fast_period = self->telem_hz_ > 0 ? (1000u / self->telem_hz_) : 20u;
            if (static_cast<std::uint32_t>(now_ms - self->last_fast_tx_ms_) >= fast_period) {
                self->last_fast_tx_ms_ = now_ms;
                std::array<std::uint8_t, kStudioMaxPayload> buf{};
                const std::size_t n = EncodeTelemetryFast(fast, buf.data(), buf.size());
                self->SendFrame(HostMsgType::TelemetryFast, buf.data(), n);
            }

            const bool new_shot = event.shot_number != self->last_event_shot_;
            if (new_shot || static_cast<std::uint32_t>(now_ms - self->last_event_tx_ms_) >= 1000u) {
                self->last_event_tx_ms_ = now_ms;
                self->last_event_shot_ = event.shot_number;
                event.rx_frames = static_cast<std::uint16_t>(self->parser_.StudioFrames());
                event.rx_crc_errors = static_cast<std::uint16_t>(self->parser_.CrcErrors());
                event.tx_drops = self->tx_drops_;
                std::array<std::uint8_t, kStudioMaxPayload> buf{};
                const std::size_t n = EncodeTelemetryEvent(event, buf.data(), buf.size());
                self->SendFrame(HostMsgType::TelemetryEvent, buf.data(), n);
            }

            const VisionSnapshot vis = self->GetVisionSnapshot(now_ms);
            const bool new_vision = vis.rx_ok != self->last_sent_vision_ok_;
            const std::uint32_t vision_gap = static_cast<std::uint32_t>(now_ms - self->last_vision_tx_ms_);
            if (vision_gap >= (new_vision ? kVisionMinGapMs : kVisionHeartbeatMs)) {
                self->last_vision_tx_ms_ = now_ms;
                self->last_sent_vision_ok_ = vis.rx_ok;
                TelemetryVisionPayload vp{};
                vp.board_ms = now_ms;
                vp.yaw_rad = vis.frame.yaw_rad;
                vp.vision_ts_ms = vis.frame.timestamp_ms;
                vp.t_offset_ms = vis.frame.t_offset_ms;
                vp.age_ms = vis.age_ms;
                vp.rx_ok = static_cast<std::uint16_t>(vis.rx_ok & 0xFFFFu);
                vp.rx_invalid = static_cast<std::uint16_t>(vis.rx_invalid & 0xFFFFu);
                vp.rx_crc_errors = static_cast<std::uint16_t>(self->parser_.CrcErrors() & 0xFFFFu);
                if (vis.online) { vp.flags |= (1u << 0); }
                if (vis.ever_seen) { vp.flags |= (1u << 1); }
                if (vis.has_target) { vp.flags |= (1u << 2); }
                if (vis.dir_sign_mismatch) { vp.flags |= (1u << 3); }
                vp.state = vis.frame.state;
                vp.direction = static_cast<std::uint8_t>(vis.frame.direction);
                vp.distance_mode = static_cast<std::uint8_t>(vis.frame.distance_mode);
                std::array<std::uint8_t, 26> vbuf{};
                const std::size_t vn = EncodeTelemetryVision(vp, vbuf.data(), vbuf.size());
                self->SendFrame(HostMsgType::TelemetryVision, vbuf.data(), vn);
            }
        }

        LibXR::Thread::SleepUntil(wake, kHostPollMs);
    }
}
}
