#ifndef PTP_MESSAGE_H
#define PTP_MESSAGE_H

#include <cstdint>
#include <cstring>

/**
 * Simplified PTP Algorithm (2 consecutive messages)
 *
 * Master sends 2 consecutive messages:
 *   MSG1: T1 = master's send time
 *   MSG2: T4 = master's send time (immediately after MSG1)
 *
 * Slave receives and calculates:
 *   T2 = receive time of MSG1
 *   T3 = receive time of MSG2
 *   offset = ((T2 - T1) + (T3 - T4)) / 2
 *
 * No DELAY_REQ/DELAY_RESP needed - slave does all the calculation!
 */
struct alignas(8) PTPMessage {
    uint32_t seq_num;           // Sequence number (1 or 2)
    uint32_t origin;            // Sender ID (RSU=0, VM1=1001, VM2=1002, etc.)
    uint64_t timestamp;         // Master's send timestamp (T1 for MSG1, T4 for MSG2)

    PTPMessage()
        : seq_num(0), origin(0), timestamp(0) {}

    PTPMessage(uint32_t seq, uint32_t org, uint64_t ts)
        : seq_num(seq), origin(org), timestamp(ts) {}

    uint16_t serialize(uint8_t* buffer) const {
        uint16_t offset = 0;
        std::memcpy(buffer + offset, &seq_num, sizeof(seq_num)); offset += sizeof(seq_num);
        std::memcpy(buffer + offset, &origin, sizeof(origin)); offset += sizeof(origin);
        std::memcpy(buffer + offset, &timestamp, sizeof(timestamp)); offset += sizeof(timestamp);
        return offset;  // Total: 16 bytes
    }

    void deserialize(const uint8_t* buffer) {
        uint16_t offset = 0;
        std::memcpy(&seq_num, buffer + offset, sizeof(seq_num)); offset += sizeof(seq_num);
        std::memcpy(&origin, buffer + offset, sizeof(origin)); offset += sizeof(origin);
        std::memcpy(&timestamp, buffer + offset, sizeof(timestamp)); offset += sizeof(timestamp);
    }

    static constexpr uint16_t serialized_size() {
        return 16;  // 4 + 4 + 8
    }
} __attribute__((packed));

#endif // PTP_MESSAGE_H
