#include "tension_modbus.hpp"

namespace dart {

std::uint32_t TensionBaudRateFromCode(std::uint8_t baud_code) {
    switch (baud_code) {
    case 0: return 4800;
    case 1: return 9600;
    case 2: return 19200;
    case 3: return 38400;
    case 4: return 57600;
    case 5: return 115200;
    default: return 0;
    }
}

std::uint16_t ModbusCrc16(const std::uint8_t *data, std::size_t length) {
    std::uint16_t crc = 0xFFFF;
    if (data == nullptr || length == 0) {
        return crc;
    }
    for (std::size_t index = 0; index < length; ++index) {
        crc ^= data[index];
        for (std::uint8_t bit = 0; bit < 8; ++bit) {
            if ((crc & 1U) != 0U) {
                crc = static_cast<std::uint16_t>((crc >> 1U) ^ 0xA001U);
            } else {
                crc = static_cast<std::uint16_t>(crc >> 1U);
            }
        }
    }
    return crc;
}

std::array<std::uint8_t, kTensionRequestSize> BuildTensionReadRequest(std::uint8_t addr) {
    std::array<std::uint8_t, kTensionRequestSize> frame{
        addr,
        kTensionFuncRead,
        static_cast<std::uint8_t>(kTensionRegStart >> 8U),
        static_cast<std::uint8_t>(kTensionRegStart & 0xFFU),
        static_cast<std::uint8_t>(kTensionRegCount >> 8U),
        static_cast<std::uint8_t>(kTensionRegCount & 0xFFU),
        0,
        0,
    };
    const std::uint16_t crc = ModbusCrc16(frame.data(), 6);
    frame[6] = static_cast<std::uint8_t>(crc & 0xFFU);
    frame[7] = static_cast<std::uint8_t>(crc >> 8U);
    return frame;
}

std::array<std::uint8_t, kModbusReadRequestSize> BuildModbusReadRegs(
    std::uint8_t addr, std::uint16_t start_reg, std::uint16_t count) {
    std::array<std::uint8_t, kModbusReadRequestSize> frame{addr, kTensionFuncRead,
        static_cast<std::uint8_t>(start_reg >> 8), static_cast<std::uint8_t>(start_reg),
        static_cast<std::uint8_t>(count >> 8), static_cast<std::uint8_t>(count), 0, 0};
    const auto crc = ModbusCrc16(frame.data(), 6);
    frame[6] = static_cast<std::uint8_t>(crc);
    frame[7] = static_cast<std::uint8_t>(crc >> 8);
    return frame;
}

std::array<std::uint8_t, kModbusWriteRequestSize> BuildModbusWriteSingleReg(
    std::uint8_t addr, std::uint16_t reg, std::uint16_t value) {
    std::array<std::uint8_t, kModbusWriteRequestSize> frame{addr, kModbusFuncWriteSingle,
        static_cast<std::uint8_t>(reg >> 8), static_cast<std::uint8_t>(reg),
        static_cast<std::uint8_t>(value >> 8), static_cast<std::uint8_t>(value), 0, 0};
    const auto crc = ModbusCrc16(frame.data(), 6);
    frame[6] = static_cast<std::uint8_t>(crc);
    frame[7] = static_cast<std::uint8_t>(crc >> 8);
    return frame;
}

std::array<std::uint8_t, 5> BuildSpecialSetBaud(std::uint8_t baud_code) {
    if (baud_code > 5) return {};
    return {kTensionSpecialMagic0, kTensionSpecialMagic1, kTensionSpecialSetBaud,
            kTensionSpecialSetBaudCmd, baud_code};
}

ModbusParseStatus ParseModbusReadRegs(const std::uint8_t *data, std::size_t length,
                                      std::uint8_t expected_addr, std::uint16_t *values,
                                      std::size_t value_count) {
    const std::size_t expected = 5 + value_count * 2;
    if (!data || !values || value_count == 0 || length < 2) return ModbusParseStatus::Incomplete;
    if (data[0] != expected_addr) return ModbusParseStatus::Invalid;
    if (data[1] == kTensionFuncException) {
        if (length < kTensionExceptionSize) return ModbusParseStatus::Incomplete;
        const auto crc = static_cast<std::uint16_t>(data[3]) |
                         static_cast<std::uint16_t>(data[4] << 8);
        return ModbusCrc16(data, 3) == crc ? ModbusParseStatus::Exception : ModbusParseStatus::Invalid;
    }
    if (data[1] != kTensionFuncRead) return ModbusParseStatus::Invalid;
    if (length < expected) return ModbusParseStatus::Incomplete;
    if (data[2] != value_count * 2) return ModbusParseStatus::Invalid;
    const auto crc = static_cast<std::uint16_t>(data[expected - 2]) |
                     static_cast<std::uint16_t>(data[expected - 1] << 8);
    if (ModbusCrc16(data, expected - 2) != crc) return ModbusParseStatus::Invalid;
    for (std::size_t i = 0; i < value_count; ++i)
        values[i] = static_cast<std::uint16_t>(data[3 + i * 2] << 8) | data[4 + i * 2];
    return ModbusParseStatus::Ok;
}

ModbusParseStatus ParseModbusWriteSingleEcho(const std::uint8_t *data, std::size_t length,
                                             std::uint8_t expected_addr, std::uint16_t reg,
                                             std::uint16_t value) {
    if (!data || length < 2) return ModbusParseStatus::Incomplete;
    if (data[0] != expected_addr || data[1] != kModbusFuncWriteSingle) return ModbusParseStatus::Invalid;
    if (length < kModbusWriteResponseSize) return ModbusParseStatus::Incomplete;
    const auto crc = static_cast<std::uint16_t>(data[6]) | static_cast<std::uint16_t>(data[7] << 8);
    if (ModbusCrc16(data, 6) != crc) return ModbusParseStatus::Invalid;
    const auto got_reg = static_cast<std::uint16_t>(data[2] << 8) | data[3];
    const auto got_value = static_cast<std::uint16_t>(data[4] << 8) | data[5];
    return got_reg == reg && got_value == value ? ModbusParseStatus::Ok : ModbusParseStatus::Invalid;
}

ModbusParseStatus ParseTensionResponse(const std::uint8_t *data, std::size_t length,
                                       std::uint8_t expected_addr, std::int32_t &value) {
    if (data == nullptr || length < 2) {
        return ModbusParseStatus::Incomplete;
    }
    if (data[0] != expected_addr) {
        return ModbusParseStatus::Invalid;
    }
    if (data[1] == kTensionFuncException) {
        if (length < kTensionExceptionSize) {
            return ModbusParseStatus::Incomplete;
        }
        const std::uint16_t expected_crc = static_cast<std::uint16_t>(data[3]) |
                                            static_cast<std::uint16_t>(data[4] << 8U);
        return ModbusCrc16(data, 3) == expected_crc ? ModbusParseStatus::Exception
                                                     : ModbusParseStatus::Invalid;
    }
    if (data[1] == kTensionFuncRead) {
        if (length < kTensionResponseSize) {
            return ModbusParseStatus::Incomplete;
        }
        if (data[2] != kTensionResponseDataBytes) {
            return ModbusParseStatus::Invalid;
        }
        const std::uint16_t expected_crc = static_cast<std::uint16_t>(data[7]) |
                                            static_cast<std::uint16_t>(data[8] << 8U);
        if (ModbusCrc16(data, 7) != expected_crc) {
            return ModbusParseStatus::Invalid;
        }
        const std::uint16_t sign = static_cast<std::uint16_t>(data[3] << 8U) | data[4];
        const std::uint16_t magnitude = static_cast<std::uint16_t>(data[5] << 8U) | data[6];
        if (sign > 1) {
            return ModbusParseStatus::Invalid;
        }
        value = sign == 1 ? -static_cast<std::int32_t>(magnitude)
                          : static_cast<std::int32_t>(magnitude);
        return ModbusParseStatus::Ok;
    }
    return ModbusParseStatus::Invalid;
}

}
