#ifndef RSU_H
#define RSU_H

#include <cstdint>
#include <cstring>
#include <vector>
#include <mutex>
#include <random>
#include <thread>
#include <atomic>
#include <chrono>
#include "debug.h"

// ===================================================
// QUADRANT SYSTEM (usado por RSU e Protocol)
// ===================================================

enum Quadrant : uint8_t {
    QUADRANT_NONE   = 0,
    QUADRANT_NORTH  = 1,
    QUADRANT_SOUTH  = 2,
    QUADRANT_EAST   = 3,
    QUADRANT_WEST   = 4
};

inline const char* quadrant_str(Quadrant q) {
    switch (q) {
        case QUADRANT_NORTH: return "NORTH";
        case QUADRANT_SOUTH: return "SOUTH";
        case QUADRANT_EAST:  return "EAST";
        case QUADRANT_WEST:  return "WEST";
        default: return "NONE";
    }
}

// ===================================================
// RSU - Road Side Unit
// ===================================================

/**
 * RSU - Encapsula todas as responsabilidades da Road Side Unit:
 *
 * - Quadrant management
 * - Session key generation and distribution
 * - MAC generation and verification
 * - Group member management
 * - Member timeout detection
 *
 * Uso:
 *   RSU rsu(origin, quadrant);
 *   rsu.add_member(...);
 *   uint32_t mac = rsu.generate_mac(...);
 */
class RSU {
public:
    static constexpr uint64_t MEMBER_TIMEOUT_US = 10'000'000;  // 10 segundos
    static constexpr size_t MAC_SIZE = 6;

    // ========== MEMBER INFO ==========
    struct Member {
        uint8_t mac[MAC_SIZE];
        uint64_t last_seen_time;
        Quadrant quadrant;

        Member(const uint8_t* m, uint64_t time, Quadrant quad)
            : last_seen_time(time), quadrant(quad)
        {
            std::memcpy(mac, m, MAC_SIZE);
        }

        bool mac_equals(const uint8_t* other) const {
            return std::memcmp(mac, other, MAC_SIZE) == 0;
        }
    };

    // ========== CONSTRUCTOR ==========

    RSU(uint32_t origin, Quadrant quadrant)
        : _origin(origin)
        , _quadrant(quadrant)
        , _session_key(0)
    {
        generate_session_key();
        Debug::log("[RSU] Initialized origin=", origin,
                   " quadrant=", quadrant_str(quadrant));
    }

    // ========== QUADRANT ==========

    Quadrant get_quadrant() const { return _quadrant; }

    void set_quadrant(Quadrant q) {
        _quadrant = q;
        Debug::log("[RSU] Changed to quadrant ", quadrant_str(q));
    }

    // ========== SESSION KEY ==========

    void generate_session_key() {
        _session_key = 0xDEADBEEF ^ (_quadrant << 24) ^ (_origin << 16);

        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<uint32_t> dis(0, 0xFFFFFF);
        _session_key ^= dis(gen);

        Debug::log("[RSU] Generated session_key=0x",
                   std::hex, _session_key, std::dec,
                   " for ", quadrant_str(_quadrant));
    }

    void set_session_key(uint32_t key) {
        _session_key = key;
        Debug::log("[RSU] Set session_key=0x",
                   std::hex, key, std::dec);
    }

    uint32_t get_session_key() const { return _session_key; }

    // ========== MAC GENERATION ==========

    uint32_t generate_mac(uint32_t origin,
                          uint64_t timestamp,
                          uint16_t type,
                          const uint8_t* payload,
                          uint16_t payload_len) const
    {
        uint32_t mac = _session_key;

        mac ^= origin;
        mac ^= static_cast<uint32_t>(timestamp & 0xFFFFFFFF);
        mac ^= static_cast<uint32_t>((timestamp >> 32) & 0xFFFFFFFF);
        mac ^= static_cast<uint32_t>(type);

        if (payload && payload_len > 0) {
            uint32_t payload_hash = 0;
            size_t hash_bytes = (payload_len < 4) ? payload_len : 4;
            std::memcpy(&payload_hash, payload, hash_bytes);
            mac ^= payload_hash;
        }

        return mac;
    }

    bool verify_mac(uint32_t origin,
                    uint64_t timestamp,
                    uint16_t type,
                    const uint8_t* payload,
                    uint16_t payload_len,
                    uint32_t received_mac) const
    {
        return generate_mac(origin, timestamp, type, payload, payload_len) == received_mac;
    }

    // ========== MEMBER MANAGEMENT ==========

    void add_member(const uint8_t* mac, Quadrant quadrant, uint64_t timestamp) {
        std::lock_guard<std::mutex> lock(_mutex);

        for (auto& member : _members) {
            if (member.mac_equals(mac)) {
                member.last_seen_time = timestamp;
                return;
            }
        }

        _members.emplace_back(mac, timestamp, quadrant);
        Debug::log("[RSU] Added member MAC=",
                   static_cast<int>(mac[0]), ":", static_cast<int>(mac[1]), ":",
                   static_cast<int>(mac[2]), ":", static_cast<int>(mac[3]), ":",
                   static_cast<int>(mac[4]), ":", static_cast<int>(mac[5]),
                   " quadrant=", quadrant_str(quadrant),
                   " (total: ", _members.size(), ")");
    }

    void update_member(const uint8_t* mac, uint64_t timestamp) {
        std::lock_guard<std::mutex> lock(_mutex);
        for (auto& member : _members) {
            if (member.mac_equals(mac)) {
                member.last_seen_time = timestamp;
                return;
            }
        }
    }

    void remove_member(const uint8_t* mac) {
        std::lock_guard<std::mutex> lock(_mutex);
        auto it = _members.begin();
        while (it != _members.end()) {
            if (it->mac_equals(mac)) {
                Debug::log("[RSU] Removed member");
                it = _members.erase(it);
                return;
            } else {
                ++it;
            }
        }
    }

    bool is_member(const uint8_t* mac) const {
        std::lock_guard<std::mutex> lock(_mutex);
        for (const auto& member : _members) {
            if (member.mac_equals(mac)) {
                return true;
            }
        }
        return false;
    }

    size_t member_count() const {
        std::lock_guard<std::mutex> lock(_mutex);
        return _members.size();
    }

    std::vector<Member> get_members() const {
        std::lock_guard<std::mutex> lock(_mutex);
        return _members;
    }

    // ========== TIMEOUT DETECTION ==========

    void check_timeouts(uint64_t current_time) {
        std::lock_guard<std::mutex> lock(_mutex);
        auto it = _members.begin();
        while (it != _members.end()) {
            // Usa aritmética com sinal para evitar underflow
            // (pode acontecer se timestamps estiverem dessincronizados)
            int64_t elapsed = static_cast<int64_t>(current_time) - static_cast<int64_t>(it->last_seen_time);

            // Se elapsed negativo, há alguma anomalia de timestamp - não remove membro
            if (elapsed < 0) {
                Debug::log("[RSU] Warning: negative elapsed time, skipping timeout check");
                ++it;
                continue;
            }

            if (static_cast<uint64_t>(elapsed) > MEMBER_TIMEOUT_US) {
                Debug::log("[RSU] Member TIMED OUT (", elapsed / 1000000, "s)");
                it = _members.erase(it);
            } else {
                ++it;
            }
        }
    }

    // ========== GETTERS ==========

    uint32_t get_origin() const { return _origin; }

private:
    uint32_t _origin;
    Quadrant _quadrant;
    uint32_t _session_key;

    std::vector<Member> _members;
    mutable std::mutex _mutex;
};

#endif // RSU_H