#pragma once
#include <cstdint>
#include <cstring>

// Tipos de mensagens para Time-Triggered Publish-Subscribe (P1-P6)
enum MessageType : uint8_t
{
    MSG_DATA              = 0x00,  // Mensagem de dados genérica (compatibilidade com Entrega 3)
    MSG_INTEREST          = 0x01,  // Mensagem de interesse (P4)
    MSG_RESPONSE          = 0x02,  // Mensagem de resposta periódica (P4)
    MSG_CLOCK             = 0x03,  // Mensagem de sincronização PTP (P5)
    MSG_JOIN              = 0x05,  // Mensagem de solicitação de entrada em grupo (P6)
    MSG_KEY_DISTRIBUTION  = 0x06,  // Mensagem de distribuição de chave de sessão (P6)
    MSG_SHUTDOWN          = 0xFF   // Mensagem de shutdown (poison pill para threads)
};

class Message
{
public:
    static constexpr uint16_t MAX_PAYLOAD = 1024;

    // -----------------------------
    // Campos da Entrega 3 + Passo 4
    // -----------------------------
    uint8_t msg_type = MSG_DATA;      // tipo da mensagem (novo para Passo 4)
    uint32_t origin = 0;              // identificador do emissor
    uint16_t size = 0;                // tamanho do payload
    uint8_t payload[MAX_PAYLOAD] {};  // bytes da mensagem

    Message() = default;

    Message(uint32_t origin_id, const void *data, uint16_t len)
        : origin(origin_id)
    {
        set_payload(data, len);
    }

    // -----------------------------
    // Definir payload
    // -----------------------------
    void set_payload(const void *data, uint16_t len)
    {
        if (len > MAX_PAYLOAD) len = MAX_PAYLOAD;
        std::memcpy(payload, data, len);
        size = len;
    }

    // -----------------------------
    // Serializar para um buffer
    //
    // Formato no wire/shm:
    // [msg_type:1][origin:4][size:2][payload:size]
    // -----------------------------
    uint16_t serialize(uint8_t *out) const
    {
        uint16_t off = 0;

        // msg_type (1 byte) - novo para Passo 4
        std::memcpy(out + off, &msg_type, sizeof(msg_type));
        off += sizeof(msg_type);

        std::memcpy(out + off, &origin, sizeof(origin));
        off += sizeof(origin);

        std::memcpy(out + off, &size, sizeof(size));
        off += sizeof(size);

        std::memcpy(out + off, payload, size);
        off += size;

        return off;
    }

    // -----------------------------
    // Deserializar de um buffer
    // -----------------------------
    void deserialize(const uint8_t *in)
    {
        uint16_t off = 0;

        // msg_type (1 byte) - novo para Passo 4
        std::memcpy(&msg_type, in + off, sizeof(msg_type));
        off += sizeof(msg_type);

        std::memcpy(&origin, in + off, sizeof(origin));
        off += sizeof(origin);

        std::memcpy(&size, in + off, sizeof(size));
        off += sizeof(size);

        if (size > MAX_PAYLOAD) size = MAX_PAYLOAD;

        std::memcpy(payload, in + off, size);
    }
};
