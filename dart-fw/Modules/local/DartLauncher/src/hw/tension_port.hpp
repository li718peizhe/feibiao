#pragma once
#include "host_protocol.hpp"
#include "mutex.hpp"
#include "semaphore.hpp"
#include "thread.hpp"
#include "tension_modbus.hpp"
#include "timebase.hpp"
#include "uart.hpp"
#include <cstdint>

namespace dart {
struct TensionChannel {
    std::int32_t raw = 0;
    std::uint32_t samples = 0;
    std::uint32_t timeouts = 0;
    std::uint32_t exceptions = 0;
    std::uint32_t errors = 0;
    std::uint32_t age_ms = 0;
    bool valid = false;
};

struct TensionSnapshot {
    TensionChannel left{};
    TensionChannel right{};
};

class TensionPort {
public:
    explicit TensionPort(LibXR::UART &uart);
    TensionSnapshot Read();

    bool RequestConfigRead();
    bool RequestConfigWrite(const Rs485CfgWritePayload &req);
    bool RequestBaudMigrate(std::uint8_t target_baud_code);
    bool PollConfigResult(Rs485CfgStatusPayload &out);
    std::uint8_t ActiveBaudCode();

private:
    struct ChannelState {
        std::int32_t raw = 0;
        std::uint32_t samples = 0;
        std::uint32_t timeouts = 0;
        std::uint32_t exceptions = 0;
        std::uint32_t errors = 0;
        std::uint32_t received_ms = 0;
        bool valid = false;
    };

    enum class PendingOp : std::uint8_t { None, Read, Write, BaudMigrate };

    static void ThreadMain(TensionPort *self);
    void StartupProbe();
    void SetBaudCode(std::uint8_t baud_code, bool latch);
    std::uint32_t TurnaroundMs() const;
    std::uint32_t RxPollStepMs() const;
    std::uint32_t ResponseTimeoutMs() const;

    void PollStation(std::uint8_t addr, ChannelState &channel);
    bool ReadRegisters(std::uint8_t addr, std::uint16_t start_reg, std::uint16_t count,
                       std::uint16_t *out_regs);
    bool WriteSingleRegister(std::uint8_t addr, std::uint16_t reg, std::uint16_t value);
    bool ReadStationConfig(std::uint8_t addr, Rs485StationSnapshot &snap);
    void ExecuteConfigRead(Rs485CfgStatusPayload &res);
    void ExecuteConfigWrite(const Rs485CfgWritePayload &req, Rs485CfgStatusPayload &res);
    void ExecuteBaudMigrate(std::uint8_t target_code, Rs485CfgStatusPayload &res);

    LibXR::UART &uart_;
    LibXR::Thread thread_;
    LibXR::Semaphore tx_sem_{0};
    LibXR::Semaphore rx_sem_{0};
    LibXR::WriteOperation tx_op_;
    LibXR::ReadOperation rx_op_;
    LibXR::Mutex mutex_;
    ChannelState left_{};
    ChannelState right_{};

    std::uint8_t active_baud_code_ = kTensionDefaultBaudCode;
    std::uint8_t hw_baud_code_ = kTensionDefaultBaudCode;
    PendingOp pending_op_ = PendingOp::None;
    Rs485CfgWritePayload pending_write_{};
    std::uint8_t pending_baud_code_ = kTensionDefaultBaudCode;
    bool config_result_ready_ = false;
    Rs485CfgStatusPayload config_result_{};
};
}
