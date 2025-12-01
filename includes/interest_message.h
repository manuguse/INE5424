#ifndef INTEREST_MESSAGE_H
#define INTEREST_MESSAGE_H

#include <cstdint>
#include <cstring>

// Interest Message for Time-Triggered Publish-Subscribe
// P6: I = {origin, timestamp, type, period, MAC}
// (TI, TF are extensions for windowed interests)
struct alignas(8) InterestMessage
{
    static const uint16_t MAX_PAYLOAD = 512;

    uint32_t seq_num;       // Sequence number para rastreamento
    uint32_t origin;        // Identificador do componente interessado
    uint8_t requester_mac[6]; // MAC address completo do requester
    uint64_t timestamp;     // Timestamp em microsegundos desde epoch (Unix time)
    uint16_t type;          // Tipo de dado (IEEE 1451 TEDS code)
    uint32_t period;        // Período desejado em microsegundos
    uint64_t TI;            // Tempo de início (us desde epoch) - quando começar a enviar
    uint64_t TF;            // Tempo de fim (us desde epoch) - quando parar de enviar
    uint32_t mac;           // P6: Message Authentication Code

    InterestMessage()
        : seq_num(0), origin(0), timestamp(0), type(0), period(0), TI(0), TF(0), mac(0)
    {
        std::memset(requester_mac, 0, 6);
    }

    InterestMessage(uint32_t seq, uint32_t org, const uint8_t* rmac, uint64_t ts, uint16_t t, uint32_t p, uint64_t ti, uint64_t tf, uint32_t m = 0)
        : seq_num(seq), origin(org), timestamp(ts), type(t), period(p), TI(ti), TF(tf), mac(m)
    {
        std::memcpy(requester_mac, rmac, 6);
    }

    // Serializa para buffer (retorna tamanho serializado)
    uint16_t serialize(uint8_t* buffer) const
    {
        uint16_t offset = 0;

        // seq_num (4 bytes)
        std::memcpy(buffer + offset, &seq_num, sizeof(seq_num));
        offset += sizeof(seq_num);

        // origin (4 bytes)
        std::memcpy(buffer + offset, &origin, sizeof(origin));
        offset += sizeof(origin);

        // requester_mac (6 bytes)
        std::memcpy(buffer + offset, requester_mac, 6);
        offset += 6;

        // timestamp (8 bytes)
        std::memcpy(buffer + offset, &timestamp, sizeof(timestamp));
        offset += sizeof(timestamp);

        // type (2 bytes)
        std::memcpy(buffer + offset, &type, sizeof(type));
        offset += sizeof(type);

        // period (4 bytes)
        std::memcpy(buffer + offset, &period, sizeof(period));
        offset += sizeof(period);

        // TI (8 bytes)
        std::memcpy(buffer + offset, &TI, sizeof(TI));
        offset += sizeof(TI);

        // TF (8 bytes)
        std::memcpy(buffer + offset, &TF, sizeof(TF));
        offset += sizeof(TF);

        // mac (4 bytes) - P6
        std::memcpy(buffer + offset, &mac, sizeof(mac));
        offset += sizeof(mac);

        return offset;  // Total: 48 bytes (was 44)
    }

    // Deserializa de buffer
    void deserialize(const uint8_t* buffer)
    {
        uint16_t offset = 0;

        // seq_num (4 bytes)
        std::memcpy(&seq_num, buffer + offset, sizeof(seq_num));
        offset += sizeof(seq_num);

        // origin (4 bytes)
        std::memcpy(&origin, buffer + offset, sizeof(origin));
        offset += sizeof(origin);

        // requester_mac (6 bytes)
        std::memcpy(requester_mac, buffer + offset, 6);
        offset += 6;

        // timestamp (8 bytes)
        std::memcpy(&timestamp, buffer + offset, sizeof(timestamp));
        offset += sizeof(timestamp);

        // type (2 bytes)
        std::memcpy(&type, buffer + offset, sizeof(type));
        offset += sizeof(type);

        // period (4 bytes)
        std::memcpy(&period, buffer + offset, sizeof(period));
        offset += sizeof(period);

        // TI (8 bytes)
        std::memcpy(&TI, buffer + offset, sizeof(TI));
        offset += sizeof(TI);

        // TF (8 bytes)
        std::memcpy(&TF, buffer + offset, sizeof(TF));
        offset += sizeof(TF);

        // mac (4 bytes) - P6
        std::memcpy(&mac, buffer + offset, sizeof(mac));
        offset += sizeof(mac);
    }

    // Tamanho total da mensagem serializada
    static constexpr uint16_t serialized_size()
    {
        return 48;  // Fixed size for network protocol (was 44, +4 for MAC)
    }
} __attribute__((packed));

#endif // INTEREST_MESSAGE_H
