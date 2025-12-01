#ifndef JOIN_MESSAGE_H
#define JOIN_MESSAGE_H

#include <cstdint>
#include <cstring>

/**
 * P6: JoinMessage
 *
 * Mensagem enviada por veículos para solicitar entrada em um grupo/quadrante.
 * RSU recebe JOIN e responde com KEY_DISTRIBUTION.
 *
 * Fluxo:
 * 1. Veículo sincroniza PTP com RSU do quadrante
 * 2. Veículo envia JOIN
 * 3. RSU adiciona veículo ao grupo
 * 4. RSU envia KEY_DISTRIBUTION com session_key
 */
struct alignas(8) JoinMessage {
    uint32_t origin;       // ID do veículo solicitante
    uint64_t timestamp;    // Timestamp de quando enviou JOIN
    uint8_t quadrant;      // Quadrante que quer entrar (1-4)
    uint8_t _padding[3];   // Padding para alinhamento

    JoinMessage()
        : origin(0), timestamp(0), quadrant(0)
    {
        std::memset(_padding, 0, sizeof(_padding));
    }

    JoinMessage(uint32_t org, uint64_t ts, uint8_t quad)
        : origin(org), timestamp(ts), quadrant(quad)
    {
        std::memset(_padding, 0, sizeof(_padding));
    }

    uint16_t serialize(uint8_t* buffer) const {
        uint16_t offset = 0;
        std::memcpy(buffer + offset, &origin, sizeof(origin));
        offset += sizeof(origin);
        std::memcpy(buffer + offset, &timestamp, sizeof(timestamp));
        offset += sizeof(timestamp);
        std::memcpy(buffer + offset, &quadrant, sizeof(quadrant));
        offset += sizeof(quadrant);
        std::memcpy(buffer + offset, _padding, sizeof(_padding));
        offset += sizeof(_padding);
        return offset;  // Total: 16 bytes
    }

    void deserialize(const uint8_t* buffer) {
        uint16_t offset = 0;
        std::memcpy(&origin, buffer + offset, sizeof(origin));
        offset += sizeof(origin);
        std::memcpy(&timestamp, buffer + offset, sizeof(timestamp));
        offset += sizeof(timestamp);
        std::memcpy(&quadrant, buffer + offset, sizeof(quadrant));
        offset += sizeof(quadrant);
        std::memcpy(_padding, buffer + offset, sizeof(_padding));
        offset += sizeof(_padding);
    }

    static constexpr uint16_t serialized_size() {
        return 16;  // 4 + 8 + 1 + 3
    }
} __attribute__((packed));

#endif // JOIN_MESSAGE_H
