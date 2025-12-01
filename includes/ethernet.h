#pragma once

#include <array>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <algorithm>

class Ethernet
{
public:
    static constexpr std::size_t ADDRESS_SIZE   = 6;
    static constexpr std::size_t HEADER_SIZE    = 14;   // dst(6) + src(6) + ethertype(2)
    static constexpr std::size_t PAYLOAD_MTU    = 1500; // bytes de payload (sem FCS)
    static constexpr std::size_t FRAME_MAX_SIZE = HEADER_SIZE + PAYLOAD_MTU;

    using Protocol = std::uint16_t;

    // Protocol constants
    static constexpr Protocol PROTOCOL_TEST = 0x88B5;

    // ===================================================
    // MAC Address
    // ===================================================
    struct Address {
        std::array<std::uint8_t, ADDRESS_SIZE> bytes{};

        Address() = default;

        explicit Address(const std::array<std::uint8_t, ADDRESS_SIZE> &b)
            : bytes(b) {}

        bool operator==(const Address &other) const {
            return bytes == other.bytes;
        }

        bool operator!=(const Address &other) const {
            return !(*this == other);
        }

        static Address broadcast() {
            Address a;
            a.bytes.fill(0xFF);
            return a;
        }

        static Address zero() {
            Address a;
            a.bytes.fill(0x00);
            return a;
        }
    };

    // Helpers to convert between Address and raw bytes
    static inline Address from_bytes(const std::uint8_t* b)
    {
        std::array<std::uint8_t, ADDRESS_SIZE> a{};
        std::memcpy(a.data(), b, ADDRESS_SIZE);
        return Address(a);
    }

    static inline void to_bytes(const Address& a, std::uint8_t* out)
    {
        std::memcpy(out, a.bytes.data(), ADDRESS_SIZE);
    }

    // ===================================================
    // Frame Ethernet (sem FCS)
    // ===================================================
    struct Frame {
        std::uint8_t dst[ADDRESS_SIZE];
        std::uint8_t src[ADDRESS_SIZE];
        Protocol ethertype;                  // em ordem de rede (big-endian)
        std::uint8_t payload[PAYLOAD_MTU]{}; // dados
        std::uint16_t payload_size{0};       // quantos bytes de payload são válidos

        // tamanho total em bytes que deve ser enviado no raw socket
        std::size_t size_on_wire() const {
            return HEADER_SIZE + payload_size;
        }

        // preenche o payload com 'size' bytes
        void set_payload(const void *data, std::uint16_t size) {
            if (size > PAYLOAD_MTU) {
                size = PAYLOAD_MTU;
            }
            std::memcpy(payload, data, size);
            payload_size = size;
        }
    } __attribute__((packed));
};
