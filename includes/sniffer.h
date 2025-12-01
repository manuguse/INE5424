#pragma once

#include <cstdint>
#include <cstring>
#include "debug.h"
#include "message.h"
#include "interest_message.h"
#include "response_message.h"
#include "ptp_message.h"
#include "join_message.h"             // P6
#include "key_distribution_message.h" // P6
#include "group_manager.h"            // P6: for quadrant_str()

namespace Sniffer {

inline const char* msg_type_str(uint8_t t) {
    switch (t) {
        case MSG_DATA: return "DATA";
        case MSG_INTEREST: return "INTEREST";
        case MSG_RESPONSE: return "RESPONSE";
        case MSG_CLOCK: return "CLOCK";
        case MSG_JOIN: return "JOIN";                         // P6
        case MSG_KEY_DISTRIBUTION: return "KEY_DIST";         // P6
        case MSG_SHUTDOWN: return "SHUTDOWN";
        default: return "UNKNOWN";
    }
}

inline const char* ptp_seq_str(uint32_t seq) {
    switch (seq) {
        case 1: return "MSG1";
        case 2: return "MSG2";
        default: return "MSG_UNKNOWN";
    }
}

// P6: Forward declarations
inline void log_join_message(const char* where, const uint8_t* buf, uint16_t len);
inline void log_key_distribution_message(const char* where, const uint8_t* buf, uint16_t len);

// Decodifica rapidamente um buffer de Message serializada e imprime detalhes
inline void log_message(const char* where, const uint8_t* buf, uint16_t len) {
    if (!buf || len < (sizeof(uint8_t) + sizeof(uint32_t) + sizeof(uint16_t))) {
        Debug::log("[Sniff] ", where, " malformed: len=", len);
        return;
    }

    uint16_t off = 0;
    uint8_t msg_type = 0;
    uint32_t origin = 0;
    uint16_t size = 0;

    std::memcpy(&msg_type, buf + off, sizeof(msg_type));
    off += sizeof(msg_type);
    std::memcpy(&origin, buf + off, sizeof(origin));
    off += sizeof(origin);
    std::memcpy(&size, buf + off, sizeof(size));
    off += sizeof(size);

    Debug::log("[Sniff] ", where, " type=", msg_type_str(msg_type),
               " origin=", origin, " payload_size=", size);

    if (off + size > len) {
        // Payload maior que buffer informado; evita leitura inválida
        Debug::log("[Sniff] ", where, " payload truncated: size=", size, " len=", len);
        return;
    }

    const uint8_t* payload = buf + off;

    if (msg_type == MSG_INTEREST) {
        if (size >= InterestMessage::serialized_size()) {
            InterestMessage im{};
            im.deserialize(payload);
            // Copiar campos para variáveis locais para evitar bind de referência a campos packed
            const uint32_t im_seq      = im.seq_num;
            const uint32_t im_origin   = im.origin;
            const uint16_t im_type     = im.type;
            const uint32_t im_period   = im.period;
            const uint64_t im_ti       = im.TI;
            const uint64_t im_tf       = im.TF;
            Debug::log("[Sniff] INTEREST seq=", im_seq,
                       " req_origin=", im_origin,
                       " type=0x", std::hex, im_type, std::dec,
                       " period_us=", im_period,
                       " TI=", im_ti,
                       " TF=", im_tf);
        } else {
            Debug::log("[Sniff] INTEREST payload too small: ", size);
        }
    } else if (msg_type == MSG_RESPONSE) {
        if (size >= ResponseMessage::min_serialized_size()) {
            ResponseMessage rm{};
            rm.deserialize(payload);
            // Copiar campos para variáveis locais para evitar bind de referência a campos packed
            const uint32_t rm_seq        = rm.seq_num;
            const uint32_t rm_int_seq    = rm.interest_seq;
            const uint32_t rm_origin     = rm.origin;
            const uint16_t rm_type_code  = rm.type;
            const uint16_t rm_val_sz     = rm.value_size;
            Debug::log("[Sniff] RESPONSE seq=", rm_seq,
                       " interest_seq=", rm_int_seq,
                       " origin=", rm_origin,
                       " type=0x", std::hex, rm_type_code, std::dec,
                       " value_size=", rm_val_sz);
        } else {
            Debug::log("[Sniff] RESPONSE payload too small: ", size);
        }
    } else if (msg_type == MSG_JOIN) {
        // P6: JOIN message
        log_join_message(where, payload, size);
    } else if (msg_type == MSG_KEY_DISTRIBUTION) {
        // P6: KEY_DISTRIBUTION message
        log_key_distribution_message(where, payload, size);
    }
}

// Decodifica e imprime detalhes de uma mensagem PTP (2-message algorithm)
inline void log_ptp_message(const char* where, const uint8_t* buf, uint16_t len) {
    if (!buf || len < PTPMessage::serialized_size()) {
        Debug::log("[Sniff] ", where, " PTP malformed: len=", len,
                   " expected=", PTPMessage::serialized_size());
        return;
    }

    PTPMessage ptp;
    ptp.deserialize(buf);

    // Copiar campos para variáveis locais (evitar binding de campos packed)
    const uint32_t seq = ptp.seq_num;
    const uint32_t org = ptp.origin;
    const uint64_t ts = ptp.timestamp;

    Debug::log("[Sniff] ", where, " PTP ", ptp_seq_str(seq),
               " origin=", org,
               " timestamp=", ts);
}

// P6: Decodifica e imprime JOIN message
inline void log_join_message(const char* where, const uint8_t* buf, uint16_t len) {
    if (!buf || len < JoinMessage::serialized_size()) {
        Debug::log("[Sniff] ", where, " JOIN malformed: len=", len,
                   " expected=", JoinMessage::serialized_size());
        return;
    }

    JoinMessage join;
    join.deserialize(buf);

    const uint32_t org = join.origin;
    const uint64_t ts = join.timestamp;
    const uint8_t quad = join.quadrant;

    Debug::log("[Sniff] ", where, " JOIN origin=", org,
               " quadrant=", quadrant_str(static_cast<Quadrant>(quad)),
               " timestamp=", ts);
}

// P6: Decodifica e imprime KEY_DISTRIBUTION message
inline void log_key_distribution_message(const char* where, const uint8_t* buf, uint16_t len) {
    if (!buf || len < KeyDistributionMessage::serialized_size()) {
        Debug::log("[Sniff] ", where, " KEY_DIST malformed: len=", len,
                   " expected=", KeyDistributionMessage::serialized_size());
        return;
    }

    KeyDistributionMessage key_dist;
    key_dist.deserialize(buf);

    const uint32_t org = key_dist.origin;
    const uint64_t ts = key_dist.timestamp;
    const uint32_t key = key_dist.session_key;
    const uint8_t quad = key_dist.quadrant;

    Debug::log("[Sniff] ", where, " KEY_DIST origin=", org,
               " quadrant=", quadrant_str(static_cast<Quadrant>(quad)),
               " session_key=0x", std::hex, key, std::dec,
               " timestamp=", ts);
}

} // namespace Sniffer