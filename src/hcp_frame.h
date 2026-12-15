#pragma once

#include <stddef.h>
#include <stdint.h>

namespace HcpFrame {
    enum class Result { Idle, Malformed, CrcError, Other, Request };

    inline uint16_t checksum(const uint8_t *bytes, size_t size) {
        uint16_t crc = 0xffff;
        for (size_t i = 0; i < size; ++i) {
            crc ^= bytes[i];
            for (int bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xa001 : 0);
        }
        return crc;
    }

    inline Result classify(const uint8_t *bytes, size_t size, uint8_t slaveId) {
        if (size < 4 || size > 256) return Result::Malformed;
        if (checksum(bytes, size)) return Result::CrcError;
        if (bytes[0] != 0 && bytes[0] != slaveId) return Result::Other;
        // Check PDU bounds before indexing the variable-length fields.
        if (bytes[1] == 0x10) {  // Write multiple registers
            if (bytes[0] != 0) return Result::Other;
            if (size < 11 || bytes[6] + 9u != size || bytes[4] || 2 * bytes[5] != bytes[6])
                return Result::Malformed;
        } else if (bytes[1] == 0x17) {  // Read/write multiple registers
            if (bytes[0] == 0) return Result::Other;
            if (size < 17 || bytes[4] || bytes[5] < 2 || bytes[5] > 8 || bytes[10] + 13u != size || bytes[8] || 2 * bytes[9] != bytes[10])
                return Result::Malformed;
        } else {
            return Result::Other;
        }
        if (bytes[1] == 0x10)
            return size == 27 && bytes[2] == 0x9d && bytes[3] == 0x31 ? Result::Request : Result::Other;
        return bytes[2] == 0x9c && bytes[3] == 0xb9 && bytes[6] == 0x9c && bytes[7] == 0x41
            ? Result::Request : Result::Other;
    }
}
