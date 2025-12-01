#ifndef RESPONSE_MESSAGE_H
#define RESPONSE_MESSAGE_H

#include <cstdint>
#include <cstring>

// Response Message for Time-Triggered Publish-Subscribe
// P6: R = {origin, timestamp, type, value, MAC}
struct alignas(8) ResponseMessage
{
    static const uint16_t MAX_VALUE_SIZE = 400;  // Tamanho máximo do valor (dados do sensor)

    uint32_t seq_num;       // Sequence number desta response
    uint32_t interest_seq;  // Sequence number do interest que gerou esta response
    uint32_t origin;        // Identificador do componente que gerou a resposta
    uint64_t timestamp;     // Timestamp em microsegundos desde epoch
    uint16_t type;          // Tipo de dado (IEEE 1451 TEDS code)
    uint16_t value_size;    // Tamanho real do value (MOVED BEFORE value for alignment)
    uint8_t value[MAX_VALUE_SIZE];  // Dados do sensor/atuador
    uint32_t mac;           // P6: Message Authentication Code

    ResponseMessage()
        : seq_num(0), interest_seq(0), origin(0), timestamp(0), type(0), value_size(0), mac(0)
    {
        std::memset(value, 0, MAX_VALUE_SIZE);
    }

    ResponseMessage(uint32_t seq, uint32_t int_seq, uint32_t org, uint64_t ts, uint16_t t, const void* val, uint16_t val_sz, uint32_t m = 0)
        : seq_num(seq), interest_seq(int_seq), origin(org), timestamp(ts), type(t), value_size(val_sz > MAX_VALUE_SIZE ? MAX_VALUE_SIZE : val_sz), mac(m)
    {
        std::memcpy(value, val, value_size);
    }

    // Serializa para buffer (retorna tamanho serializado)
    uint16_t serialize(uint8_t* buffer) const
    {
        uint16_t offset = 0;

        // seq_num (4 bytes)
        std::memcpy(buffer + offset, &seq_num, sizeof(seq_num));
        offset += sizeof(seq_num);

        // interest_seq (4 bytes)
        std::memcpy(buffer + offset, &interest_seq, sizeof(interest_seq));
        offset += sizeof(interest_seq);

        // origin (4 bytes)
        std::memcpy(buffer + offset, &origin, sizeof(origin));
        offset += sizeof(origin);

        // timestamp (8 bytes)
        std::memcpy(buffer + offset, &timestamp, sizeof(timestamp));
        offset += sizeof(timestamp);

        // type (2 bytes)
        std::memcpy(buffer + offset, &type, sizeof(type));
        offset += sizeof(type);

        // value_size (2 bytes) - NOW BEFORE value array
        std::memcpy(buffer + offset, &value_size, sizeof(value_size));
        offset += sizeof(value_size);

        // value (value_size bytes)
        std::memcpy(buffer + offset, value, value_size);
        offset += value_size;

        // mac (4 bytes) - P6
        std::memcpy(buffer + offset, &mac, sizeof(mac));
        offset += sizeof(mac);

        return offset;  // 28 + value_size bytes (was 24)
    }

    // Deserializa de buffer
    void deserialize(const uint8_t* buffer)
    {
        uint16_t offset = 0;

        // seq_num (4 bytes)
        std::memcpy(&seq_num, buffer + offset, sizeof(seq_num));
        offset += sizeof(seq_num);

        // interest_seq (4 bytes)
        std::memcpy(&interest_seq, buffer + offset, sizeof(interest_seq));
        offset += sizeof(interest_seq);

        // origin (4 bytes)
        std::memcpy(&origin, buffer + offset, sizeof(origin));
        offset += sizeof(origin);

        // timestamp (8 bytes)
        std::memcpy(&timestamp, buffer + offset, sizeof(timestamp));
        offset += sizeof(timestamp);

        // type (2 bytes)
        std::memcpy(&type, buffer + offset, sizeof(type));
        offset += sizeof(type);

        // value_size (2 bytes) - NOW BEFORE value array
        std::memcpy(&value_size, buffer + offset, sizeof(value_size));
        offset += sizeof(value_size);

        // Validar value_size
        if (value_size > MAX_VALUE_SIZE) {
            value_size = MAX_VALUE_SIZE;
        }

        // value (value_size bytes)
        std::memcpy(value, buffer + offset, value_size);
        offset += value_size;

        // mac (4 bytes) - P6
        std::memcpy(&mac, buffer + offset, sizeof(mac));
        offset += sizeof(mac);
    }

    // Tamanho mínimo da mensagem serializada (sem valor)
    static constexpr uint16_t min_serialized_size()
    {
        return sizeof(seq_num) + sizeof(interest_seq) + sizeof(origin) + sizeof(timestamp) + sizeof(type) + sizeof(value_size) + sizeof(mac);  // 28 bytes (was 24)
    }

    // Tamanho total da mensagem serializada com valor atual
    uint16_t serialized_size() const
    {
        return min_serialized_size() + value_size;
    }
} __attribute__((packed));

#endif // RESPONSE_MESSAGE_H
