#ifndef MAC_GENERATOR_H
#define MAC_GENERATOR_H

#include <cstdint>
#include <cstring>

/**
 * P6: MACGenerator
 *
 * Gera e verifica MACs (Message Authentication Codes) para autenticação
 * de mensagens INTEREST e RESPONSE.
 *
 * Algoritmo: XOR simples (conforme especificação P6)
 *
 * MAC = session_key XOR origin XOR timestamp_low XOR timestamp_high XOR type XOR payload_hash
 *
 * IMPORTANTE: Este é um algoritmo SIMPLES para fins educacionais.
 * Em produção, usar algoritmos criptográficos robustos (HMAC-SHA256, etc).
 */
class MACGenerator {
public:
    /**
     * Gera MAC usando XOR simples com session_key
     *
     * @param origin ID do sender
     * @param timestamp Timestamp da mensagem
     * @param type Tipo da mensagem (TEDS code)
     * @param payload Ponteiro para payload (pode ser NULL)
     * @param payload_len Tamanho do payload
     * @param session_key Chave de sessão do quadrante
     * @return MAC de 32 bits
     */
    static uint32_t generate_mac(uint32_t origin,
                                  uint64_t timestamp,
                                  uint16_t type,
                                  const uint8_t* payload,
                                  uint16_t payload_len,
                                  uint32_t session_key)
    {
        uint32_t mac = session_key;

        // XOR com origin
        mac ^= origin;

        // XOR com timestamp (lower 32 bits)
        mac ^= static_cast<uint32_t>(timestamp & 0xFFFFFFFF);

        // XOR com timestamp (upper 32 bits)
        mac ^= static_cast<uint32_t>((timestamp >> 32) & 0xFFFFFFFF);

        // XOR com type
        mac ^= static_cast<uint32_t>(type);

        // XOR com hash do payload (primeiros 4 bytes ou menos)
        if (payload && payload_len > 0) {
            uint32_t payload_hash = 0;
            size_t hash_bytes = (payload_len < 4) ? payload_len : 4;
            std::memcpy(&payload_hash, payload, hash_bytes);
            mac ^= payload_hash;
        }

        return mac;
    }

    /**
     * Verifica se MAC recebido é válido
     *
     * @param origin ID do sender
     * @param timestamp Timestamp da mensagem
     * @param type Tipo da mensagem
     * @param payload Ponteiro para payload (pode ser NULL)
     * @param payload_len Tamanho do payload
     * @param received_mac MAC recebido na mensagem
     * @param session_key Chave de sessão do quadrante
     * @return true se MAC válido, false caso contrário
     */
    static bool verify_mac(uint32_t origin,
                           uint64_t timestamp,
                           uint16_t type,
                           const uint8_t* payload,
                           uint16_t payload_len,
                           uint32_t received_mac,
                           uint32_t session_key)
    {
        uint32_t calculated_mac = generate_mac(origin, timestamp, type,
                                                payload, payload_len, session_key);
        return (calculated_mac == received_mac);
    }

    /**
     * Gera MAC para InterestMessage completa
     *
     * @param origin Origin do interesse
     * @param timestamp Timestamp do interesse
     * @param type Tipo de dado (TEDS code)
     * @param period Período de resposta
     * @param ti Timestamp inicial
     * @param tf Timestamp final
     * @param session_key Chave de sessão
     * @return MAC de 32 bits
     */
    static uint32_t generate_interest_mac(uint32_t origin,
                                           uint64_t timestamp,
                                           uint16_t type,
                                           uint32_t period,
                                           uint64_t ti,
                                           uint64_t tf,
                                           uint32_t session_key)
    {
        // Cria payload temporário com campos do interesse
        uint8_t payload[20];
        uint16_t offset = 0;

        std::memcpy(payload + offset, &period, sizeof(period));
        offset += sizeof(period);
        std::memcpy(payload + offset, &ti, sizeof(ti));
        offset += sizeof(ti);
        std::memcpy(payload + offset, &tf, sizeof(tf));
        offset += sizeof(tf);

        return generate_mac(origin, timestamp, type, payload, offset, session_key);
    }

    /**
     * Gera MAC para ResponseMessage completa
     *
     * @param origin Origin da resposta
     * @param timestamp Timestamp da resposta
     * @param type Tipo de dado (TEDS code)
     * @param value Valor da resposta
     * @param value_size Tamanho do valor
     * @param session_key Chave de sessão
     * @return MAC de 32 bits
     */
    static uint32_t generate_response_mac(uint32_t origin,
                                           uint64_t timestamp,
                                           uint16_t type,
                                           const uint8_t* value,
                                           uint16_t value_size,
                                           uint32_t session_key)
    {
        return generate_mac(origin, timestamp, type, value, value_size, session_key);
    }
};

#endif // MAC_GENERATOR_H
