#ifndef KEY_DISTRIBUTION_MESSAGE_H
#define KEY_DISTRIBUTION_MESSAGE_H

#include <cstdint>
#include <cstring>

/**
 * P6: KeyDistributionMessage
 *
 * Mensagem enviada por RSUs (líderes de grupo) para distribuir session_key
 * aos membros do grupo após receberem JOIN.
 *
 * Fluxo:
 * 1. RSU recebe JOIN de veículo
 * 2. RSU adiciona veículo ao grupo
 * 3. RSU envia KEY_DISTRIBUTION (broadcast no quadrante)
 * 4. Veículo recebe e armazena session_key
 * 5. Veículo pode agora enviar/receber mensagens com MAC
 *
 * IMPORTANTE: session_key é ESTÁTICA por quadrante (gerada no boot da RSU)
 */
struct alignas(8) KeyDistributionMessage {
    uint32_t origin;           // ID da RSU (líder do quadrante)
    uint64_t timestamp;        // Timestamp da distribuição
    uint32_t session_key;      // Chave de sessão (32 bits para XOR)
    uint8_t quadrant;          // Quadrante do grupo (1-4)
    uint8_t _padding[3];       // Padding para alinhamento

    KeyDistributionMessage()
        : origin(0), timestamp(0), session_key(0), quadrant(0)
    {
        std::memset(_padding, 0, sizeof(_padding));
    }

    KeyDistributionMessage(uint32_t org, uint64_t ts, uint32_t key, uint8_t quad)
        : origin(org), timestamp(ts), session_key(key), quadrant(quad)
    {
        std::memset(_padding, 0, sizeof(_padding));
    }

    uint16_t serialize(uint8_t* buffer) const {
        uint16_t offset = 0;
        std::memcpy(buffer + offset, &origin, sizeof(origin));
        offset += sizeof(origin);
        std::memcpy(buffer + offset, &timestamp, sizeof(timestamp));
        offset += sizeof(timestamp);
        std::memcpy(buffer + offset, &session_key, sizeof(session_key));
        offset += sizeof(session_key);
        std::memcpy(buffer + offset, &quadrant, sizeof(quadrant));
        offset += sizeof(quadrant);
        std::memcpy(buffer + offset, _padding, sizeof(_padding));
        offset += sizeof(_padding);
        return offset;  // Total: 20 bytes
    }

    void deserialize(const uint8_t* buffer) {
        uint16_t offset = 0;
        std::memcpy(&origin, buffer + offset, sizeof(origin));
        offset += sizeof(origin);
        std::memcpy(&timestamp, buffer + offset, sizeof(timestamp));
        offset += sizeof(timestamp);
        std::memcpy(&session_key, buffer + offset, sizeof(session_key));
        offset += sizeof(session_key);
        std::memcpy(&quadrant, buffer + offset, sizeof(quadrant));
        offset += sizeof(quadrant);
        std::memcpy(_padding, buffer + offset, sizeof(_padding));
        offset += sizeof(_padding);
    }

    static constexpr uint16_t serialized_size() {
        return 20;  // 4 + 8 + 4 + 1 + 3
    }
} __attribute__((packed));

#endif // KEY_DISTRIBUTION_MESSAGE_H
