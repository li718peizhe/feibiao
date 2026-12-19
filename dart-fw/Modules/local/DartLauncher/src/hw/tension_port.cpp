#include "tension_port.hpp"
#include "timebase.hpp"
#include <algorithm>
#include <array>

namespace dart {
namespace {
constexpr std::uint32_t kTxTimeoutMs = 30;
constexpr std::uint32_t kRxChunkTimeoutMs = 10;
constexpr std::uint32_t kSlowResponseTimeoutMs = 80;
constexpr std::uint32_t kSlowTurnaroundMs = 15;
constexpr std::uint32_t kSlowRxPollStepMs = 3;
constexpr std::uint32_t kFastResponseTimeoutMs = 25;
constexpr std::uint32_t kFastTurnaroundMs = 3;
constexpr std::uint32_t kFastRxPollStepMs = 1;
constexpr std::uint32_t kWritePersistMs = 30;
constexpr std::uint32_t kBaudSwitchSettlingMs = 400;
constexpr std::size_t kThreadStackBytes = 1536;
}

TensionPort::TensionPort(LibXR::UART &uart)
    : uart_(uart), tx_op_(tx_sem_, kTxTimeoutMs), rx_op_(rx_sem_, kRxChunkTimeoutMs) {
    // MX_USART1_UART_Init 已按 9600 初始化，避免在构造期与后台线程重复调用 SetConfig。
    thread_.Create(this, ThreadMain, "dart_tension", kThreadStackBytes, LibXR::Thread::Priority::LOW);
}

std::uint32_t TensionPort::TurnaroundMs() const {
    return (active_baud_code_ != 0xFFu && active_baud_code_ >= 4u) ? kFastTurnaroundMs : kSlowTurnaroundMs;
}

std::uint32_t TensionPort::RxPollStepMs() const {
    return (active_baud_code_ != 0xFFu && active_baud_code_ >= 4u) ? kFastRxPollStepMs : kSlowRxPollStepMs;
}

std::uint32_t TensionPort::ResponseTimeoutMs() const {
    return (active_baud_code_ != 0xFFu && active_baud_code_ >= 4u) ? kFastResponseTimeoutMs : kSlowResponseTimeoutMs;
}

void TensionPort::SetBaudCode(std::uint8_t baud_code, bool latch) {
    const std::uint32_t baud = TensionBaudRateFromCode(baud_code);
    if (baud == 0) { return; }
    if (baud_code != hw_baud_code_) {
        for (int attempt = 0; attempt < 5; ++attempt) {
            const auto err = uart_.SetConfig({baud, LibXR::UART::Parity::NO_PARITY, 8, 1});
            if (err == LibXR::ErrorCode::OK) {
                hw_baud_code_ = baud_code;
                break;
            }
            LibXR::Thread::Sleep(5);
        }
        LibXR::Thread::Sleep(10);
    }
    static_cast<void>(uart_.read_port_->ClearQueuedData());
    if (latch) {
        LibXR::Mutex::LockGuard lock(mutex_);
        active_baud_code_ = baud_code;
    }
}

std::uint8_t TensionPort::ActiveBaudCode() {
    LibXR::Mutex::LockGuard lock(mutex_);
    return active_baud_code_;
}

void TensionPort::StartupProbe() {
    // 先按默认 9600 探测，避免出厂 9600 传感器开机就发生错波特率帧错误与冗余 SetConfig。
    SetBaudCode(kTensionDefaultBaudCode, true);
    PollStation(kTensionRightAddr, right_);
    LibXR::Thread::Sleep(TurnaroundMs());
    PollStation(kTensionLeftAddr, left_);

    bool any_default = false;
    {
        LibXR::Mutex::LockGuard lock(mutex_);
        any_default = right_.valid || left_.valid;
    }
    if (!any_default) {
        SetBaudCode(kTensionFastBaudCode, true);
        PollStation(kTensionRightAddr, right_);
        LibXR::Thread::Sleep(TurnaroundMs());
        PollStation(kTensionLeftAddr, left_);

        bool any_fast = false;
        {
            LibXR::Mutex::LockGuard lock(mutex_);
            any_fast = right_.valid || left_.valid;
        }
        if (!any_fast) {
            SetBaudCode(kTensionDefaultBaudCode, true);
        }
    }
}

void TensionPort::ThreadMain(TensionPort *self) {
    self->StartupProbe();
    while (true) {
        PendingOp op = PendingOp::None;
        Rs485CfgWritePayload write_req{};
        std::uint8_t baud_code = kTensionDefaultBaudCode;
        {
            LibXR::Mutex::LockGuard lock(self->mutex_);
            op = self->pending_op_;
            write_req = self->pending_write_;
            baud_code = self->pending_baud_code_;
        }

        if (op != PendingOp::None) {
            Rs485CfgStatusPayload result{};
            if (op == PendingOp::Read) {
                self->ExecuteConfigRead(result);
            } else if (op == PendingOp::Write) {
                self->ExecuteConfigWrite(write_req, result);
            } else if (op == PendingOp::BaudMigrate) {
                self->ExecuteBaudMigrate(baud_code, result);
            }
            {
                LibXR::Mutex::LockGuard lock(self->mutex_);
                self->config_result_ = result;
                self->config_result_ready_ = true;
                self->pending_op_ = PendingOp::None;
            }
            LibXR::Thread::Sleep(self->TurnaroundMs());
            continue;
        }

        self->PollStation(kTensionRightAddr, self->right_);
        LibXR::Thread::Sleep(self->TurnaroundMs());
        self->PollStation(kTensionLeftAddr, self->left_);
        LibXR::Thread::Sleep(self->TurnaroundMs());
    }
}

bool TensionPort::RequestConfigRead() {
    LibXR::Mutex::LockGuard lock(mutex_);
    if (pending_op_ != PendingOp::None) { return false; }
    pending_op_ = PendingOp::Read;
    return true;
}

bool TensionPort::RequestConfigWrite(const Rs485CfgWritePayload &req) {
    LibXR::Mutex::LockGuard lock(mutex_);
    if (pending_op_ != PendingOp::None) { return false; }
    pending_write_ = req;
    pending_op_ = PendingOp::Write;
    return true;
}

bool TensionPort::RequestBaudMigrate(std::uint8_t target_baud_code) {
    LibXR::Mutex::LockGuard lock(mutex_);
    if (pending_op_ != PendingOp::None) { return false; }
    pending_baud_code_ = target_baud_code;
    pending_op_ = PendingOp::BaudMigrate;
    return true;
}

bool TensionPort::PollConfigResult(Rs485CfgStatusPayload &out) {
    LibXR::Mutex::LockGuard lock(mutex_);
    if (!config_result_ready_) { return false; }
    out = config_result_;
    config_result_ready_ = false;
    return true;
}

void TensionPort::PollStation(std::uint8_t addr, ChannelState &channel) {
    static_cast<void>(uart_.read_port_->ClearQueuedData());
    const auto request = BuildTensionReadRequest(addr);
    if (uart_.Write({request.data(), request.size()}, tx_op_) != LibXR::ErrorCode::OK) {
        LibXR::Mutex::LockGuard lock(mutex_);
        ++channel.timeouts;
        return;
    }

    std::array<std::uint8_t, kTensionResponseSize> buffer{};
    std::size_t received = 0;
    const std::uint32_t start = LibXR::Timebase::GetMilliseconds();
    const std::uint32_t timeout_ms = ResponseTimeoutMs();
    const std::uint32_t step_ms = RxPollStepMs();
    while (true) {
        const std::uint32_t now = LibXR::Timebase::GetMilliseconds();
        if (static_cast<std::uint32_t>(now - start) >= timeout_ms) {
            break;
        }
        const std::size_t available = uart_.read_port_->Size();
        if (available > 0 && received < buffer.size()) {
            const std::size_t count = std::min(available, buffer.size() - received);
            if (uart_.Read({buffer.data() + received, count}, rx_op_) != LibXR::ErrorCode::OK) {
                static_cast<void>(uart_.read_port_->ClearQueuedData());
                LibXR::Mutex::LockGuard lock(mutex_);
                ++channel.errors;
                return;
            }
            received += count;
            std::int32_t parsed = 0;
            const auto status = ParseTensionResponse(buffer.data(), received, addr, parsed);
            if (status == ModbusParseStatus::Ok) {
                LibXR::Mutex::LockGuard lock(mutex_);
                channel.raw = parsed;
                ++channel.samples;
                channel.received_ms = LibXR::Timebase::GetMilliseconds();
                channel.valid = true;
                return;
            }
            if (status == ModbusParseStatus::Exception) {
                LibXR::Mutex::LockGuard lock(mutex_);
                ++channel.exceptions;
                return;
            }
            if (status == ModbusParseStatus::Invalid) {
                static_cast<void>(uart_.read_port_->ClearQueuedData());
                LibXR::Mutex::LockGuard lock(mutex_);
                ++channel.errors;
                return;
            }
        } else {
            LibXR::Thread::Sleep(step_ms);
        }
    }
    static_cast<void>(uart_.read_port_->ClearQueuedData());
    LibXR::Mutex::LockGuard lock(mutex_);
    ++channel.timeouts;
}

bool TensionPort::ReadRegisters(std::uint8_t addr, std::uint16_t start_reg, std::uint16_t count,
                                std::uint16_t *out_regs) {
    if (count == 0 || count > 8 || !out_regs) { return false; }
    static_cast<void>(uart_.read_port_->ClearQueuedData());
    const auto req = BuildModbusReadRegs(addr, start_reg, count);
    if (uart_.Write({req.data(), req.size()}, tx_op_) != LibXR::ErrorCode::OK) {
        return false;
    }

    std::array<std::uint8_t, 32> buf{};
    const std::size_t expected = 5 + static_cast<std::size_t>(count) * 2;
    std::size_t received = 0;
    const std::uint32_t start = LibXR::Timebase::GetMilliseconds();
    const std::uint32_t timeout_ms = ResponseTimeoutMs();
    const std::uint32_t step_ms = RxPollStepMs();
    while (true) {
        const std::uint32_t now = LibXR::Timebase::GetMilliseconds();
        if (static_cast<std::uint32_t>(now - start) >= timeout_ms) {
            break;
        }
        const std::size_t avail = uart_.read_port_->Size();
        if (avail > 0 && received < expected) {
            const std::size_t n = std::min(avail, expected - received);
            if (uart_.Read({buf.data() + received, n}, rx_op_) != LibXR::ErrorCode::OK) {
                static_cast<void>(uart_.read_port_->ClearQueuedData());
                return false;
            }
            received += n;
            const auto st = ParseModbusReadRegs(buf.data(), received, addr, out_regs, count);
            if (st == ModbusParseStatus::Ok) { return true; }
            if (st == ModbusParseStatus::Exception || st == ModbusParseStatus::Invalid) {
                static_cast<void>(uart_.read_port_->ClearQueuedData());
                return false;
            }
        } else {
            LibXR::Thread::Sleep(step_ms);
        }
    }
    static_cast<void>(uart_.read_port_->ClearQueuedData());
    return false;
}

bool TensionPort::WriteSingleRegister(std::uint8_t addr, std::uint16_t reg, std::uint16_t value) {
    static_cast<void>(uart_.read_port_->ClearQueuedData());
    const auto req = BuildModbusWriteSingleReg(addr, reg, value);
    if (uart_.Write({req.data(), req.size()}, tx_op_) != LibXR::ErrorCode::OK) {
        return false;
    }

    std::array<std::uint8_t, kModbusWriteResponseSize> buf{};
    std::size_t received = 0;
    const std::uint32_t start = LibXR::Timebase::GetMilliseconds();
    const std::uint32_t timeout_ms = ResponseTimeoutMs();
    const std::uint32_t step_ms = RxPollStepMs();
    while (true) {
        const std::uint32_t now = LibXR::Timebase::GetMilliseconds();
        if (static_cast<std::uint32_t>(now - start) >= timeout_ms) {
            break;
        }
        const std::size_t avail = uart_.read_port_->Size();
        if (avail > 0 && received < buf.size()) {
            const std::size_t n = std::min(avail, buf.size() - received);
            if (uart_.Read({buf.data() + received, n}, rx_op_) != LibXR::ErrorCode::OK) {
                static_cast<void>(uart_.read_port_->ClearQueuedData());
                return false;
            }
            received += n;
            const auto st = ParseModbusWriteSingleEcho(buf.data(), received, addr, reg, value);
            if (st == ModbusParseStatus::Ok) { return true; }
            if (st == ModbusParseStatus::Invalid || st == ModbusParseStatus::Exception) {
                static_cast<void>(uart_.read_port_->ClearQueuedData());
                return false;
            }
        } else {
            LibXR::Thread::Sleep(step_ms);
        }
    }
    static_cast<void>(uart_.read_port_->ClearQueuedData());
    return false;
}

bool TensionPort::ReadStationConfig(std::uint8_t addr, Rs485StationSnapshot &snap) {
    snap = Rs485StationSnapshot{};
    snap.addr = addr;
    snap.baud_code = 0xFFu;

    std::array<std::uint16_t, 3> regs_low{};
    if (!ReadRegisters(addr, kTensionRegDecimalPoint, 3, regs_low.data())) {
        return false;
    }
    LibXR::Thread::Sleep(TurnaroundMs());
    std::array<std::uint16_t, 6> regs_cfg{};
    if (!ReadRegisters(addr, kTensionRegFilter, 6, regs_cfg.data())) {
        return false;
    }

    snap.online = 1;
    snap.decimal_point = static_cast<std::uint8_t>(regs_low[0] & 0xFFu);
    snap.raw = regs_low[1] == 1 ? -static_cast<std::int32_t>(regs_low[2])
                                : static_cast<std::int32_t>(regs_low[2]);
    snap.filter = static_cast<std::uint8_t>(regs_cfg[0] & 0xFFu);
    snap.ad_speed = static_cast<std::uint8_t>(regs_cfg[1] & 0xFFu);
    snap.zero_track = static_cast<std::uint8_t>(regs_cfg[2] & 0xFFu);
    snap.baud_code = static_cast<std::uint8_t>(regs_cfg[4] & 0xFFu);
    snap.value_type = static_cast<std::uint8_t>(regs_cfg[5] & 0xFFu);

    ChannelState &ch = (addr == kTensionRightAddr) ? right_ : left_;
    {
        LibXR::Mutex::LockGuard lock(mutex_);
        ch.raw = snap.raw;
        ++ch.samples;
        ch.received_ms = LibXR::Timebase::GetMilliseconds();
        ch.valid = true;
    }
    return true;
}

void TensionPort::ExecuteConfigRead(Rs485CfgStatusPayload &res) {
    res = Rs485CfgStatusPayload{};
    res.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485CfgRead);
    res.active_baud_code = active_baud_code_;

    const bool r_ok = ReadStationConfig(kTensionRightAddr, res.right);
    LibXR::Thread::Sleep(TurnaroundMs());
    const bool l_ok = ReadStationConfig(kTensionLeftAddr, res.left);

    if (r_ok && l_ok) {
        if (res.right.baud_code != res.left.baud_code) {
            res.flags |= 0x01u;
            res.status = Rs485CfgStatusCode::PartialFail;
        } else {
            res.status = Rs485CfgStatusCode::Ok;
        }
    } else if (r_ok || l_ok) {
        res.status = Rs485CfgStatusCode::PartialFail;
    } else {
        res.status = Rs485CfgStatusCode::ReadVerifyFail;
    }
}

void TensionPort::ExecuteConfigWrite(const Rs485CfgWritePayload &req, Rs485CfgStatusPayload &res) {
    res = Rs485CfgStatusPayload{};
    res.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485CfgWrite);
    res.active_baud_code = active_baud_code_;

    for (std::uint8_t addr : {kTensionRightAddr, kTensionLeftAddr}) {
        if ((req.flags & 0x01u) != 0) {
            static_cast<void>(WriteSingleRegister(addr, kTensionRegAdSpeed, req.ad_speed));
            LibXR::Thread::Sleep(kWritePersistMs);
        }
        if ((req.flags & 0x02u) != 0) {
            static_cast<void>(WriteSingleRegister(addr, kTensionRegFilter, req.filter));
            LibXR::Thread::Sleep(kWritePersistMs);
        }
        if ((req.flags & 0x04u) != 0) {
            static_cast<void>(WriteSingleRegister(addr, kTensionRegZeroTrack, req.zero_track));
            LibXR::Thread::Sleep(kWritePersistMs);
        }
    }

    const bool r_ok = ReadStationConfig(kTensionRightAddr, res.right);
    LibXR::Thread::Sleep(TurnaroundMs());
    const bool l_ok = ReadStationConfig(kTensionLeftAddr, res.left);

    auto verify = [&](const Rs485StationSnapshot &s) -> bool {
        if (!s.online) { return false; }
        if ((req.flags & 0x01u) != 0 && s.ad_speed != req.ad_speed) { return false; }
        if ((req.flags & 0x02u) != 0 && s.filter != req.filter) { return false; }
        if ((req.flags & 0x04u) != 0 && s.zero_track != req.zero_track) { return false; }
        return true;
    };
    const bool r_ver = r_ok && verify(res.right);
    const bool l_ver = l_ok && verify(res.left);
    if (r_ver && l_ver) {
        res.status = Rs485CfgStatusCode::Ok;
    } else if (r_ver || l_ver) {
        res.status = Rs485CfgStatusCode::PartialFail;
    } else {
        res.status = Rs485CfgStatusCode::ReadVerifyFail;
    }
}

void TensionPort::ExecuteBaudMigrate(std::uint8_t target_code, Rs485CfgStatusPayload &res) {
    res = Rs485CfgStatusPayload{};
    res.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485BaudMigrate);
    const std::uint8_t cur_code = ActiveBaudCode();
    const std::uint8_t old_code = cur_code <= 5u ? cur_code : kTensionDefaultBaudCode;

    if (old_code == target_code) {
        const bool r_ok = ReadStationConfig(kTensionRightAddr, res.right);
        LibXR::Thread::Sleep(TurnaroundMs());
        const bool l_ok = ReadStationConfig(kTensionLeftAddr, res.left);
        res.active_baud_code = ActiveBaudCode();
        if (r_ok && l_ok && res.right.baud_code == target_code && res.left.baud_code == target_code) {
            res.status = Rs485CfgStatusCode::Ok;
            return;
        }
    }

    const std::uint8_t src_code = (old_code == target_code)
        ? (target_code == kTensionFastBaudCode ? kTensionDefaultBaudCode : kTensionFastBaudCode)
        : old_code;

    bool r_target = false;
    bool l_target = false;
    const auto special = BuildSpecialSetBaud(target_code);
    for (int round = 0; round < 3; ++round) {
        SetBaudCode(src_code, false);
        static_cast<void>(uart_.Write({special.data(), special.size()}, tx_op_));
        LibXR::Thread::Sleep(kBaudSwitchSettlingMs);

        SetBaudCode(target_code, true);
        const bool r_ok = ReadStationConfig(kTensionRightAddr, res.right);
        LibXR::Thread::Sleep(TurnaroundMs());
        const bool l_ok = ReadStationConfig(kTensionLeftAddr, res.left);
        r_target = r_ok && res.right.baud_code == target_code;
        l_target = l_ok && res.left.baud_code == target_code;

        if (r_target && l_target) {
            res.active_baud_code = target_code;
            res.status = Rs485CfgStatusCode::Ok;
            return;
        }
        if (!r_target && !l_target) {
            break;
        }
    }

    if (r_target != l_target) {
        // 仅单台切成功：切回 src_code（使用对应超时/换向）补读滞留站真实快照，再切回 target_code 锁存
        SetBaudCode(src_code, true);
        if (!r_target) {
            static_cast<void>(ReadStationConfig(kTensionRightAddr, res.right));
        } else {
            static_cast<void>(ReadStationConfig(kTensionLeftAddr, res.left));
        }
        SetBaudCode(target_code, true);
        res.flags |= 0x01u;
        res.active_baud_code = target_code;
        res.status = Rs485CfgStatusCode::PartialFail;
        return;
    }

    SetBaudCode(src_code, true);
    const bool r_old = ReadStationConfig(kTensionRightAddr, res.right);
    LibXR::Thread::Sleep(TurnaroundMs());
    const bool l_old = ReadStationConfig(kTensionLeftAddr, res.left);
    res.active_baud_code = ActiveBaudCode();
    res.status = (r_old || l_old) ? Rs485CfgStatusCode::NeedPowerCycle
                                  : Rs485CfgStatusCode::ReadVerifyFail;
}

TensionSnapshot TensionPort::Read() {
    LibXR::Mutex::LockGuard lock(mutex_);
    TensionSnapshot snapshot;
    snapshot.left.raw = left_.raw;
    snapshot.left.samples = left_.samples;
    snapshot.left.timeouts = left_.timeouts;
    snapshot.left.exceptions = left_.exceptions;
    snapshot.left.errors = left_.errors;
    snapshot.left.valid = left_.valid;
    snapshot.right.raw = right_.raw;
    snapshot.right.samples = right_.samples;
    snapshot.right.timeouts = right_.timeouts;
    snapshot.right.exceptions = right_.exceptions;
    snapshot.right.errors = right_.errors;
    snapshot.right.valid = right_.valid;
    const std::uint32_t now = LibXR::Timebase::GetMilliseconds();
    snapshot.left.age_ms = left_.samples == 0 ? 0 : now - left_.received_ms;
    snapshot.right.age_ms = right_.samples == 0 ? 0 : now - right_.received_ms;
    return snapshot;
}
}
