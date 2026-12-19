#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace dart {
constexpr std::uint8_t kTensionRightAddr = 1;
constexpr std::uint8_t kTensionLeftAddr = 2;
constexpr std::uint16_t kTensionRegStart = 0x0002;
constexpr std::uint16_t kTensionRegCount = 2;
constexpr std::size_t kTensionRequestSize = 8;
constexpr std::size_t kTensionResponseSize = 9;
constexpr std::size_t kTensionExceptionSize = 5;
constexpr std::uint8_t kTensionFuncRead = 0x03;
constexpr std::uint8_t kTensionFuncException = 0x83;
constexpr std::uint8_t kTensionResponseDataBytes = 4;
constexpr std::size_t kModbusReadRequestSize = 8;
constexpr std::size_t kModbusWriteRequestSize = 8;
constexpr std::size_t kModbusWriteResponseSize = 8;
constexpr std::uint8_t kModbusFuncWriteSingle = 0x06;
constexpr std::uint8_t kTensionSpecialMagic0 = 0xC4;
constexpr std::uint8_t kTensionSpecialMagic1 = 0x3B;
constexpr std::uint8_t kTensionSpecialSetBaud = 0xA9;
constexpr std::uint8_t kTensionSpecialSetBaudCmd = 0x56;
constexpr std::uint8_t kTensionDefaultBaudCode = 1; // 9600
constexpr std::uint8_t kTensionFastBaudCode = 5;    // 115200
constexpr std::uint16_t kTensionRegDecimalPoint = 0x0001;
constexpr std::uint16_t kTensionRegFilter = 0x0006;
constexpr std::uint16_t kTensionRegAdSpeed = 0x0007;
constexpr std::uint16_t kTensionRegZeroTrack = 0x0008;
constexpr std::uint16_t kTensionRegBaudCode = 0x000A;
constexpr std::uint16_t kTensionRegValueType = 0x000B;
enum class ModbusParseStatus : std::uint8_t { Incomplete, Ok, Exception, Invalid };
struct TensionDeviceConfig {
    std::uint8_t address = 0;
    std::uint16_t decimal_point = 0;
    std::uint16_t baud_code = 0;
    std::uint16_t speed_code = 0;
    std::uint16_t filter = 0;
    std::uint16_t zero_track = 0;
    std::int32_t raw = 0;
};
std::uint32_t TensionBaudRateFromCode(std::uint8_t baud_code);
std::uint16_t ModbusCrc16(const std::uint8_t *data, std::size_t length);
std::array<std::uint8_t, kTensionRequestSize> BuildTensionReadRequest(std::uint8_t addr);
std::array<std::uint8_t, kModbusReadRequestSize> BuildModbusReadRegs(
    std::uint8_t addr, std::uint16_t start_reg, std::uint16_t count);
std::array<std::uint8_t, kModbusWriteRequestSize> BuildModbusWriteSingleReg(
    std::uint8_t addr, std::uint16_t reg, std::uint16_t value);
std::array<std::uint8_t, 5> BuildSpecialSetBaud(std::uint8_t baud_code);
ModbusParseStatus ParseModbusReadRegs(const std::uint8_t *data, std::size_t length,
                                      std::uint8_t expected_addr, std::uint16_t *values,
                                      std::size_t value_count);
ModbusParseStatus ParseModbusWriteSingleEcho(const std::uint8_t *data, std::size_t length,
                                             std::uint8_t expected_addr, std::uint16_t reg,
                                             std::uint16_t value);
ModbusParseStatus ParseTensionResponse(const std::uint8_t *data, std::size_t length,
                                       std::uint8_t expected_addr, std::int32_t &value);
}
