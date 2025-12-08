/**
 * Unit Tests for P6: RSU, Protocol, NIC, and RawSocket
 *
 * These tests verify the core functionality of the components in isolation,
 * without requiring QEMU or actual network interfaces.
 */

#include <iostream>
#include <sstream>
#include <cstring>
#include <cassert>
#include <vector>
#include <iomanip>
#include <thread>
#include <chrono>
#include <atomic>
#include <functional>

#include "../../includes/rsu.h"
#include "../../includes/ethernet.h"
#include "../../includes/nic.h"
#include "../../includes/protocol.h"

#define KEYDIST_ONLY 1

// =============================================================================
// TEST UTILITIES
// =============================================================================

static int tests_passed = 0;
static int tests_failed = 0;
static std::vector<std::string> failed_tests;

#define TEST(name) \
    void test_##name(); \
    struct TestRunner_##name { \
        TestRunner_##name() { \
            std::cout << "[TEST] " << #name << "... " << std::flush; \
            try { \
                test_##name(); \
                std::cout << "PASSED" << std::endl; \
                tests_passed++; \
            } catch (const std::exception& e) { \
                std::cout << "FAILED: " << e.what() << std::endl; \
                tests_failed++; \
                failed_tests.push_back(#name); \
            } \
        } \
    }; \
    static TestRunner_##name runner_##name; \
    void test_##name()

#define ASSERT_TRUE(cond) \
    if (!(cond)) { \
        throw std::runtime_error("Assertion failed: " #cond); \
    }

#define ASSERT_FALSE(cond) \
    if (cond) { \
        throw std::runtime_error("Assertion failed: NOT " #cond); \
    }

#define ASSERT_EQ(a, b) \
    if ((a) != (b)) { \
        std::ostringstream oss; \
        oss << "Assertion failed: " #a " == " #b " (" << (a) << " != " << (b) << ")"; \
        throw std::runtime_error(oss.str()); \
    }

#define ASSERT_NE(a, b) \
    if ((a) == (b)) { \
        std::ostringstream oss; \
        oss << "Assertion failed: " #a " != " #b " (both are " << (a) << ")"; \
        throw std::runtime_error(oss.str()); \
    }

#define ASSERT_GE(a, b) \
    if ((a) < (b)) { \
        std::ostringstream oss; \
        oss << "Assertion failed: " #a " >= " #b " (" << (a) << " < " << (b) << ")"; \
        throw std::runtime_error(oss.str()); \
    }

#define ASSERT_LE(a, b) \
    if ((a) > (b)) { \
        std::ostringstream oss; \
        oss << "Assertion failed: " #a " <= " #b " (" << (a) << " > " << (b) << ")"; \
        throw std::runtime_error(oss.str()); \
    }

// =============================================================================
// PROTOCOL HEADER DEFINITION (matches protocol.h)
// =============================================================================

enum MsgType : uint8_t {
    MSG_RESPONSE     = 0x00,
    MSG_INTEREST     = 0x01,
    MSG_PTP          = 0x02,
    MSG_KEYDIST      = 0x03,
    MSG_JOIN         = 0x04,
    MSG_SHUTDOWN     = 0xFF
};

struct ProtocolHeader {
    std::uint16_t src_port;
    std::uint16_t dst_port;
    std::uint16_t size;
    std::uint8_t  quadrant;
    std::uint8_t  msg_type;

    ProtocolHeader() : src_port(0), dst_port(0), size(0), quadrant(0), msg_type(0) {}

    ProtocolHeader(uint16_t sp, uint16_t dp, uint16_t sz, uint8_t q, uint8_t mt)
        : src_port(sp), dst_port(dp), size(sz), quadrant(q), msg_type(mt) {}
} __attribute__((packed));

struct TestBus {
    using Rx = std::function<void(const Ethernet::Frame&)>;
    std::vector<std::pair<Ethernet::Address, Rx>> receivers;
    void register_receiver(const Ethernet::Address& mac, Rx cb) {
        receivers.emplace_back(mac, cb);
    }
    int deliver(const Ethernet::Frame& f) {
        Ethernet::Address dst = Ethernet::from_bytes(f.dst);
        Ethernet::Address bc{{0xFF,0xFF,0xFF,0xFF,0xFF,0xFF}};
        int delivered = 0;
        for (auto& r : receivers) {
            if (dst == r.first || dst == bc) {
                r.second(f);
                delivered++;
            }
        }
        return delivered;
    }
};

class StubRawEngine {
public:
    using RxCallback = std::function<void(const Ethernet::Frame&)>;
    StubRawEngine(TestBus* bus, const Ethernet::Address& mac)
        : _bus(bus), _mac(mac) {}
    bool open() { return true; }
    void close() {}
    void set_rx_callback(RxCallback cb) { _rx = cb; if (_bus) _bus->register_receiver(_mac, cb); }
    int send(const Ethernet::Frame& f) { return _bus ? _bus->deliver(f) : 0; }
    Ethernet::Address get_network_mac() const { return _mac; }
private:
    TestBus* _bus;
    RxCallback _rx;
    Ethernet::Address _mac;
};

class StubSharedEngine {
public:
    using RxCallback = std::function<void(const Ethernet::Frame&)>;
    bool open() { return true; }
    void close() {}
    void set_rx_callback(RxCallback cb) { _rx = cb; }
    int send(const Ethernet::Frame& f) { if (_rx) { _rx(f); return static_cast<int>(f.size_on_wire()); } return 0; }
private:
    RxCallback _rx;
};

// =============================================================================
// SECTION 1: RSU UNIT TESTS
// =============================================================================
#if !KEYDIST_ONLY
TEST(rsu_constructor) {
    RSU rsu(1, QUADRANT_NORTH);
    ASSERT_EQ(rsu.get_origin(), 1u);
    ASSERT_EQ(rsu.get_quadrant(), QUADRANT_NORTH);
    ASSERT_NE(rsu.get_session_key(), 0u);
}

TEST(rsu_constructor_all_quadrants) {
    RSU rsu_north(0, QUADRANT_NORTH);
    RSU rsu_south(1, QUADRANT_SOUTH);
    RSU rsu_east(2, QUADRANT_EAST);
    RSU rsu_west(3, QUADRANT_WEST);

    ASSERT_EQ(rsu_north.get_quadrant(), QUADRANT_NORTH);
    ASSERT_EQ(rsu_south.get_quadrant(), QUADRANT_SOUTH);
    ASSERT_EQ(rsu_east.get_quadrant(), QUADRANT_EAST);
    ASSERT_EQ(rsu_west.get_quadrant(), QUADRANT_WEST);

    ASSERT_EQ(rsu_north.get_origin(), 0u);
    ASSERT_EQ(rsu_south.get_origin(), 1u);
    ASSERT_EQ(rsu_east.get_origin(), 2u);
    ASSERT_EQ(rsu_west.get_origin(), 3u);
}

TEST(rsu_quadrant_operations) {
    RSU rsu(1, QUADRANT_NORTH);
    ASSERT_EQ(rsu.get_quadrant(), QUADRANT_NORTH);

    rsu.set_quadrant(QUADRANT_SOUTH);
    ASSERT_EQ(rsu.get_quadrant(), QUADRANT_SOUTH);

    rsu.set_quadrant(QUADRANT_EAST);
    ASSERT_EQ(rsu.get_quadrant(), QUADRANT_EAST);

    rsu.set_quadrant(QUADRANT_WEST);
    ASSERT_EQ(rsu.get_quadrant(), QUADRANT_WEST);

    rsu.set_quadrant(QUADRANT_NONE);
    ASSERT_EQ(rsu.get_quadrant(), QUADRANT_NONE);
}

TEST(rsu_session_key_generation) {
    RSU rsu1(1, QUADRANT_NORTH);
    RSU rsu2(2, QUADRANT_SOUTH);

    ASSERT_NE(rsu1.get_session_key(), 0u);
    ASSERT_NE(rsu2.get_session_key(), 0u);

    // Different RSUs should have different keys (with high probability)
    ASSERT_NE(rsu1.get_session_key(), rsu2.get_session_key());
}

TEST(rsu_session_key_regeneration) {
    RSU rsu(1, QUADRANT_NORTH);
    uint32_t key1 = rsu.get_session_key();

    rsu.generate_session_key();
    uint32_t key2 = rsu.get_session_key();

    // New key should be different (with high probability)
    ASSERT_NE(key1, key2);
    ASSERT_NE(key2, 0u);
}

TEST(rsu_session_key_manual_set) {
    RSU rsu(1, QUADRANT_NORTH);
    uint32_t original_key = rsu.get_session_key();

    rsu.set_session_key(0xDEADBEEF);
    ASSERT_EQ(rsu.get_session_key(), 0xDEADBEEFu);
    ASSERT_NE(rsu.get_session_key(), original_key);

    rsu.set_session_key(0x12345678);
    ASSERT_EQ(rsu.get_session_key(), 0x12345678u);

    rsu.set_session_key(0);
    ASSERT_EQ(rsu.get_session_key(), 0u);
}

TEST(rsu_mac_generation_deterministic) {
    RSU rsu(1, QUADRANT_NORTH);
    rsu.set_session_key(0x12345678);

    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    uint32_t mac1 = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));
    uint32_t mac2 = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));

    ASSERT_EQ(mac1, mac2);
    ASSERT_NE(mac1, 0u);
}

TEST(rsu_mac_generation_different_origin) {
    RSU rsu(1, QUADRANT_NORTH);
    rsu.set_session_key(0x12345678);

    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    uint32_t mac1 = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));
    uint32_t mac2 = rsu.generate_mac(1001, 1234567890, 0x01, payload, sizeof(payload));

    ASSERT_NE(mac1, mac2);
}

TEST(rsu_mac_generation_different_timestamp) {
    RSU rsu(1, QUADRANT_NORTH);
    rsu.set_session_key(0x12345678);

    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    uint32_t mac1 = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));
    uint32_t mac2 = rsu.generate_mac(1000, 1234567891, 0x01, payload, sizeof(payload));

    ASSERT_NE(mac1, mac2);
}

TEST(rsu_mac_generation_different_type) {
    RSU rsu(1, QUADRANT_NORTH);
    rsu.set_session_key(0x12345678);

    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    uint32_t mac1 = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));
    uint32_t mac2 = rsu.generate_mac(1000, 1234567890, 0x02, payload, sizeof(payload));

    ASSERT_NE(mac1, mac2);
}

TEST(rsu_mac_generation_different_payload) {
    RSU rsu(1, QUADRANT_NORTH);
    rsu.set_session_key(0x12345678);

    uint8_t payload1[] = {0x01, 0x02, 0x03, 0x04};
    uint8_t payload2[] = {0x01, 0x02, 0x03, 0x05};
    uint32_t mac1 = rsu.generate_mac(1000, 1234567890, 0x01, payload1, sizeof(payload1));
    uint32_t mac2 = rsu.generate_mac(1000, 1234567890, 0x01, payload2, sizeof(payload2));

    ASSERT_NE(mac1, mac2);
}

TEST(rsu_mac_generation_different_session_key) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};

    rsu.set_session_key(0x12345678);
    uint32_t mac1 = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));

    rsu.set_session_key(0x87654321);
    uint32_t mac2 = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));

    ASSERT_NE(mac1, mac2);
}

TEST(rsu_mac_verification_valid) {
    RSU rsu(1, QUADRANT_NORTH);
    rsu.set_session_key(0x12345678);

    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    uint32_t generated_mac = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));

    ASSERT_TRUE(rsu.verify_mac(1000, 1234567890, 0x01, payload, sizeof(payload), generated_mac));
}

TEST(rsu_mac_verification_invalid_mac) {
    RSU rsu(1, QUADRANT_NORTH);
    rsu.set_session_key(0x12345678);

    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    uint32_t generated_mac = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));

    ASSERT_FALSE(rsu.verify_mac(1000, 1234567890, 0x01, payload, sizeof(payload), generated_mac + 1));
    ASSERT_FALSE(rsu.verify_mac(1000, 1234567890, 0x01, payload, sizeof(payload), 0));
    ASSERT_FALSE(rsu.verify_mac(1000, 1234567890, 0x01, payload, sizeof(payload), 0xFFFFFFFF));
}

TEST(rsu_mac_verification_invalid_params) {
    RSU rsu(1, QUADRANT_NORTH);
    rsu.set_session_key(0x12345678);

    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    uint32_t generated_mac = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));

    // Wrong origin
    ASSERT_FALSE(rsu.verify_mac(1001, 1234567890, 0x01, payload, sizeof(payload), generated_mac));
    // Wrong timestamp
    ASSERT_FALSE(rsu.verify_mac(1000, 1234567891, 0x01, payload, sizeof(payload), generated_mac));
    // Wrong type
    ASSERT_FALSE(rsu.verify_mac(1000, 1234567890, 0x02, payload, sizeof(payload), generated_mac));
}

TEST(rsu_mac_generation_null_payload) {
    RSU rsu(1, QUADRANT_NORTH);
    rsu.set_session_key(0x12345678);

    uint32_t mac1 = rsu.generate_mac(1000, 1234567890, 0x01, nullptr, 0);
    uint32_t mac2 = rsu.generate_mac(1000, 1234567890, 0x01, nullptr, 0);

    ASSERT_EQ(mac1, mac2);
    ASSERT_NE(mac1, 0u);
}

TEST(rsu_mac_generation_empty_payload) {
    RSU rsu(1, QUADRANT_NORTH);
    rsu.set_session_key(0x12345678);

    uint8_t payload[] = {};
    uint32_t mac1 = rsu.generate_mac(1000, 1234567890, 0x01, payload, 0);
    uint32_t mac2 = rsu.generate_mac(1000, 1234567890, 0x01, nullptr, 0);

    // Both should produce same result
    ASSERT_EQ(mac1, mac2);
}

TEST(rsu_mac_generation_large_payload) {
    RSU rsu(1, QUADRANT_NORTH);
    rsu.set_session_key(0x12345678);

    uint8_t payload[1000];
    for (int i = 0; i < 1000; i++) payload[i] = static_cast<uint8_t>(i & 0xFF);

    uint32_t mac = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));
    ASSERT_NE(mac, 0u);

    // Should be deterministic
    uint32_t mac2 = rsu.generate_mac(1000, 1234567890, 0x01, payload, sizeof(payload));
    ASSERT_EQ(mac, mac2);
}

TEST(rsu_add_member) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac1[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};
    uint8_t mac2[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x11};

    ASSERT_EQ(rsu.member_count(), 0u);

    rsu.add_member(mac1, QUADRANT_NORTH, 1000000);
    ASSERT_EQ(rsu.member_count(), 1u);
    ASSERT_TRUE(rsu.is_member(mac1));
    ASSERT_FALSE(rsu.is_member(mac2));

    rsu.add_member(mac2, QUADRANT_NORTH, 1000000);
    ASSERT_EQ(rsu.member_count(), 2u);
    ASSERT_TRUE(rsu.is_member(mac1));
    ASSERT_TRUE(rsu.is_member(mac2));
}

TEST(rsu_add_member_different_quadrants) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac1[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};
    uint8_t mac2[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x11};
    uint8_t mac3[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x12};
    uint8_t mac4[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x13};

    rsu.add_member(mac1, QUADRANT_NORTH, 1000000);
    rsu.add_member(mac2, QUADRANT_SOUTH, 1000000);
    rsu.add_member(mac3, QUADRANT_EAST, 1000000);
    rsu.add_member(mac4, QUADRANT_WEST, 1000000);

    ASSERT_EQ(rsu.member_count(), 4u);

    auto members = rsu.get_members();
    for (const auto& m : members) {
        if (m.mac_equals(mac1)) ASSERT_EQ(m.quadrant, QUADRANT_NORTH);
        if (m.mac_equals(mac2)) ASSERT_EQ(m.quadrant, QUADRANT_SOUTH);
        if (m.mac_equals(mac3)) ASSERT_EQ(m.quadrant, QUADRANT_EAST);
        if (m.mac_equals(mac4)) ASSERT_EQ(m.quadrant, QUADRANT_WEST);
    }
}

TEST(rsu_add_member_duplicate) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};

    rsu.add_member(mac, QUADRANT_NORTH, 1000000);
    ASSERT_EQ(rsu.member_count(), 1u);

    // Adding same member again should update timestamp, not add duplicate
    rsu.add_member(mac, QUADRANT_NORTH, 2000000);
    ASSERT_EQ(rsu.member_count(), 1u);

    auto members = rsu.get_members();
    ASSERT_EQ(members[0].last_seen_time, 2000000u);
}

TEST(rsu_update_member) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};

    rsu.add_member(mac, QUADRANT_NORTH, 1000000);

    rsu.update_member(mac, 2000000);
    ASSERT_EQ(rsu.member_count(), 1u);

    auto members = rsu.get_members();
    ASSERT_EQ(members[0].last_seen_time, 2000000u);
}

TEST(rsu_update_member_nonexistent) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t unknown_mac[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0xFF};
    rsu.update_member(unknown_mac, 3000000);
    ASSERT_EQ(rsu.member_count(), 0u);
    ASSERT_FALSE(rsu.is_member(unknown_mac));
}

TEST(rsu_remove_member) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac1[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};
    uint8_t mac2[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x11};

    rsu.add_member(mac1, QUADRANT_NORTH, 1000000);
    rsu.add_member(mac2, QUADRANT_NORTH, 1000000);
    ASSERT_EQ(rsu.member_count(), 2u);

    rsu.remove_member(mac1);
    ASSERT_EQ(rsu.member_count(), 1u);
    ASSERT_FALSE(rsu.is_member(mac1));
    ASSERT_TRUE(rsu.is_member(mac2));
}

TEST(rsu_remove_member_nonexistent) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};
    rsu.remove_member(mac);  // Should not crash
    ASSERT_EQ(rsu.member_count(), 0u);
}

TEST(rsu_remove_all_members) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac1[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};
    uint8_t mac2[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x11};
    uint8_t mac3[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x12};

    rsu.add_member(mac1, QUADRANT_NORTH, 1000000);
    rsu.add_member(mac2, QUADRANT_NORTH, 1000000);
    rsu.add_member(mac3, QUADRANT_NORTH, 1000000);
    ASSERT_EQ(rsu.member_count(), 3u);

    rsu.remove_member(mac1);
    rsu.remove_member(mac2);
    rsu.remove_member(mac3);
    ASSERT_EQ(rsu.member_count(), 0u);
}

TEST(rsu_get_members) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac1[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};
    uint8_t mac2[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x11};

    rsu.add_member(mac1, QUADRANT_NORTH, 1000000);
    rsu.add_member(mac2, QUADRANT_SOUTH, 2000000);

    auto members = rsu.get_members();
    ASSERT_EQ(members.size(), 2u);

    bool found_mac1 = false, found_mac2 = false;
    for (const auto& m : members) {
        if (m.mac_equals(mac1)) {
            found_mac1 = true;
            ASSERT_EQ(m.quadrant, QUADRANT_NORTH);
            ASSERT_EQ(m.last_seen_time, 1000000u);
        }
        if (m.mac_equals(mac2)) {
            found_mac2 = true;
            ASSERT_EQ(m.quadrant, QUADRANT_SOUTH);
            ASSERT_EQ(m.last_seen_time, 2000000u);
        }
    }
    ASSERT_TRUE(found_mac1);
    ASSERT_TRUE(found_mac2);
}

TEST(rsu_check_timeouts_no_timeout) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};

    rsu.add_member(mac, QUADRANT_NORTH, 1000000);
    ASSERT_EQ(rsu.member_count(), 1u);

    // 4 seconds later - should NOT timeout (threshold is 10s)
    rsu.check_timeouts(5000000);
    ASSERT_EQ(rsu.member_count(), 1u);
}

TEST(rsu_check_timeouts_timeout) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};

    rsu.add_member(mac, QUADRANT_NORTH, 1000000);
    ASSERT_EQ(rsu.member_count(), 1u);

    // 11 seconds later - should timeout (>10s)
    rsu.check_timeouts(12000000);
    ASSERT_EQ(rsu.member_count(), 0u);
}

TEST(rsu_check_timeouts_boundary) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};

    rsu.add_member(mac, QUADRANT_NORTH, 0);
    ASSERT_EQ(rsu.member_count(), 1u);

    // Exactly at timeout boundary (10s = 10000000us)
    rsu.check_timeouts(10000000);
    ASSERT_EQ(rsu.member_count(), 1u);  // Not removed (not > 10s)

    // Just past timeout
    rsu.check_timeouts(10000001);
    ASSERT_EQ(rsu.member_count(), 0u);  // Removed
}

TEST(rsu_check_timeouts_negative_elapsed) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};

    rsu.add_member(mac, QUADRANT_NORTH, 10000000);
    ASSERT_EQ(rsu.member_count(), 1u);

    // Check timeout at earlier time - should NOT remove member
    rsu.check_timeouts(5000000);
    ASSERT_EQ(rsu.member_count(), 1u);
}

TEST(rsu_check_timeouts_multiple_members) {
    RSU rsu(1, QUADRANT_NORTH);

    uint8_t mac1[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};
    uint8_t mac2[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x11};
    uint8_t mac3[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x12};

    rsu.add_member(mac1, QUADRANT_NORTH, 0);         // Will timeout
    rsu.add_member(mac2, QUADRANT_NORTH, 5000000);   // Will timeout
    rsu.add_member(mac3, QUADRANT_NORTH, 10000000);  // Will NOT timeout

    rsu.check_timeouts(15000001);

    ASSERT_EQ(rsu.member_count(), 1u);
    ASSERT_FALSE(rsu.is_member(mac1));
    ASSERT_FALSE(rsu.is_member(mac2));
    ASSERT_TRUE(rsu.is_member(mac3));
}

TEST(rsu_member_mac_equals) {
    uint8_t mac1[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};
    uint8_t mac2[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};
    uint8_t mac3[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x11};

    RSU::Member member(mac1, 1000000, QUADRANT_NORTH);

    ASSERT_TRUE(member.mac_equals(mac2));
    ASSERT_FALSE(member.mac_equals(mac3));
}

TEST(rsu_thread_safety_add_members) {
    RSU rsu(1, QUADRANT_NORTH);
    std::atomic<int> errors{0};

    auto add_members = [&](int start) {
        for (int i = 0; i < 100; i++) {
            uint8_t mac[] = {0x52, 0x54, 0x00, 0x12, static_cast<uint8_t>(start), static_cast<uint8_t>(i)};
            rsu.add_member(mac, QUADRANT_NORTH, 1000000 + i);
        }
    };

    std::thread t1(add_members, 0x10);
    std::thread t2(add_members, 0x20);
    std::thread t3(add_members, 0x30);

    t1.join();
    t2.join();
    t3.join();

    ASSERT_EQ(rsu.member_count(), 300u);
}
#endif

// =============================================================================
// SECTION 2: QUADRANT ENUM TESTS
// =============================================================================
#if !KEYDIST_ONLY
TEST(quadrant_str) {
    ASSERT_EQ(std::string(quadrant_str(QUADRANT_NONE)), "NONE");
    ASSERT_EQ(std::string(quadrant_str(QUADRANT_NORTH)), "NORTH");
    ASSERT_EQ(std::string(quadrant_str(QUADRANT_SOUTH)), "SOUTH");
    ASSERT_EQ(std::string(quadrant_str(QUADRANT_EAST)), "EAST");
    ASSERT_EQ(std::string(quadrant_str(QUADRANT_WEST)), "WEST");
}

TEST(quadrant_values) {
    ASSERT_EQ(static_cast<uint8_t>(QUADRANT_NONE), 0);
    ASSERT_EQ(static_cast<uint8_t>(QUADRANT_NORTH), 1);
    ASSERT_EQ(static_cast<uint8_t>(QUADRANT_SOUTH), 2);
    ASSERT_EQ(static_cast<uint8_t>(QUADRANT_EAST), 3);
    ASSERT_EQ(static_cast<uint8_t>(QUADRANT_WEST), 4);
}

TEST(quadrant_cast_roundtrip) {
    for (uint8_t i = 0; i <= 4; i++) {
        Quadrant q = static_cast<Quadrant>(i);
        uint8_t back = static_cast<uint8_t>(q);
        ASSERT_EQ(back, i);
    }
}
#endif

// =============================================================================
// SECTION 3: ETHERNET ADDRESS AND FRAME TESTS
// =============================================================================
#if !KEYDIST_ONLY
TEST(ethernet_address_equality) {
    Ethernet::Address addr1{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    Ethernet::Address addr2{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    Ethernet::Address addr3{{0x52, 0x54, 0x00, 0x12, 0x34, 0x11}};

    ASSERT_TRUE(addr1 == addr2);
    ASSERT_FALSE(addr1 == addr3);
    ASSERT_FALSE(addr1 != addr2);
    ASSERT_TRUE(addr1 != addr3);
}

TEST(ethernet_address_broadcast) {
    Ethernet::Address broadcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
    Ethernet::Address unicast{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};

    for (int i = 0; i < 6; i++) {
        ASSERT_EQ(broadcast.bytes[i], 0xFF);
    }
    ASSERT_NE(unicast.bytes[0], 0xFF);
}

TEST(ethernet_to_bytes) {
    Ethernet::Address addr{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    uint8_t bytes[6];

    Ethernet::to_bytes(addr, bytes);

    ASSERT_EQ(bytes[0], 0x52);
    ASSERT_EQ(bytes[1], 0x54);
    ASSERT_EQ(bytes[2], 0x00);
    ASSERT_EQ(bytes[3], 0x12);
    ASSERT_EQ(bytes[4], 0x34);
    ASSERT_EQ(bytes[5], 0x10);
}

TEST(ethernet_from_bytes) {
    uint8_t bytes[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};
    Ethernet::Address addr = Ethernet::from_bytes(bytes);

    ASSERT_EQ(addr.bytes[0], 0x52);
    ASSERT_EQ(addr.bytes[1], 0x54);
    ASSERT_EQ(addr.bytes[2], 0x00);
    ASSERT_EQ(addr.bytes[3], 0x12);
    ASSERT_EQ(addr.bytes[4], 0x34);
    ASSERT_EQ(addr.bytes[5], 0x10);
}

TEST(ethernet_to_from_bytes_roundtrip) {
    Ethernet::Address original{{0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF}};
    uint8_t bytes[6];

    Ethernet::to_bytes(original, bytes);
    Ethernet::Address restored = Ethernet::from_bytes(bytes);

    ASSERT_TRUE(original == restored);
}

TEST(ethernet_frame_set_payload) {
    Ethernet::Frame frame;
    uint8_t data[] = {0x01, 0x02, 0x03, 0x04, 0x05};

    frame.set_payload(data, sizeof(data));

    ASSERT_EQ(frame.payload_size, 5);
    for (int i = 0; i < 5; i++) {
        ASSERT_EQ(frame.payload[i], data[i]);
    }
}

TEST(ethernet_frame_payload_size_limit) {
    Ethernet::Frame frame;
    uint8_t data[Ethernet::PAYLOAD_MTU + 100];
    std::memset(data, 0xAA, sizeof(data));

    frame.set_payload(data, sizeof(data));
    ASSERT_EQ(frame.payload_size, Ethernet::PAYLOAD_MTU);
}

TEST(ethernet_frame_empty_payload) {
    Ethernet::Frame frame;
    frame.set_payload(nullptr, 0);
    ASSERT_EQ(frame.payload_size, 0);
}

TEST(ethernet_frame_full_construction) {
    Ethernet::Frame frame;
    Ethernet::Address src{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    Ethernet::Address dst{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

    Ethernet::to_bytes(dst, frame.dst);
    Ethernet::to_bytes(src, frame.src);
    frame.ethertype = 0x88B5;

    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04};
    frame.set_payload(payload, sizeof(payload));

    // Verify all fields (use ASSERT_TRUE for Address comparison)
    ASSERT_TRUE(Ethernet::from_bytes(frame.src) == src);
    ASSERT_TRUE(Ethernet::from_bytes(frame.dst) == dst);
    ASSERT_EQ(frame.ethertype, 0x88B5);
    ASSERT_EQ(frame.payload_size, 4);
}
#endif

// =============================================================================
// SECTION 4: PROTOCOL HEADER TESTS
// =============================================================================
#if !KEYDIST_ONLY
TEST(protocol_header_size) {
    ASSERT_EQ(sizeof(ProtocolHeader), 8u);
}

TEST(protocol_header_quadrant_offset) {
    ProtocolHeader header;
    uint8_t* bytes = reinterpret_cast<uint8_t*>(&header);

    header.quadrant = 0xAB;
    ASSERT_EQ(bytes[6], 0xAB);
}

TEST(protocol_header_msg_type_offset) {
    ProtocolHeader header;
    uint8_t* bytes = reinterpret_cast<uint8_t*>(&header);

    header.msg_type = 0xCD;
    ASSERT_EQ(bytes[7], 0xCD);
}

TEST(protocol_header_all_fields) {
    ProtocolHeader header(100, 200, 50, QUADRANT_NORTH, MSG_JOIN);

    ASSERT_EQ(header.src_port, 100);
    ASSERT_EQ(header.dst_port, 200);
    ASSERT_EQ(header.size, 50);
    ASSERT_EQ(header.quadrant, 1);
    ASSERT_EQ(header.msg_type, MSG_JOIN);
}

TEST(protocol_header_byte_order) {
    ProtocolHeader header;
    header.src_port = 0x0102;
    header.dst_port = 0x0304;
    header.size = 0x0506;
    header.quadrant = 0x07;
    header.msg_type = 0x08;

    uint8_t* bytes = reinterpret_cast<uint8_t*>(&header);

    // Little-endian layout
    ASSERT_EQ(bytes[0], 0x02);
    ASSERT_EQ(bytes[1], 0x01);
    ASSERT_EQ(bytes[2], 0x04);
    ASSERT_EQ(bytes[3], 0x03);
    ASSERT_EQ(bytes[4], 0x06);
    ASSERT_EQ(bytes[5], 0x05);
    ASSERT_EQ(bytes[6], 0x07);
    ASSERT_EQ(bytes[7], 0x08);
}

TEST(protocol_header_msg_types) {
    ASSERT_EQ(MSG_RESPONSE, 0x00);
    ASSERT_EQ(MSG_INTEREST, 0x01);
    ASSERT_EQ(MSG_PTP, 0x02);
    ASSERT_EQ(MSG_KEYDIST, 0x03);
    ASSERT_EQ(MSG_JOIN, 0x04);
    ASSERT_EQ(MSG_SHUTDOWN, 0xFF);
}

TEST(protocol_header_serialization) {
    ProtocolHeader original(1234, 5678, 100, QUADRANT_SOUTH, MSG_KEYDIST);

    // Serialize
    uint8_t buffer[8];
    std::memcpy(buffer, &original, sizeof(original));

    // Deserialize
    ProtocolHeader restored;
    std::memcpy(&restored, buffer, sizeof(restored));

    ASSERT_EQ(restored.src_port, 1234);
    ASSERT_EQ(restored.dst_port, 5678);
    ASSERT_EQ(restored.size, 100);
    ASSERT_EQ(restored.quadrant, QUADRANT_SOUTH);
    ASSERT_EQ(restored.msg_type, MSG_KEYDIST);
}
#endif

// =============================================================================
// SECTION 5: KEYDIST PAYLOAD TESTS
// =============================================================================

TEST(keydist_payload_format) {
    uint32_t session_key = 0xDEADBEEF;
    uint8_t payload[4];
    std::memcpy(payload, &session_key, 4);

    uint32_t extracted;
    std::memcpy(&extracted, payload, 4);

    ASSERT_EQ(extracted, 0xDEADBEEFu);
}

TEST(keydist_complete_frame) {
    ProtocolHeader header(0, 0, 4, QUADRANT_NORTH, MSG_KEYDIST);
    uint32_t session_key = 0xCAFEBABE;

    uint8_t frame_payload[12];
    std::memcpy(frame_payload, &header, sizeof(header));
    std::memcpy(frame_payload + sizeof(header), &session_key, sizeof(session_key));

    // Verify header
    ProtocolHeader* h = reinterpret_cast<ProtocolHeader*>(frame_payload);
    ASSERT_EQ(h->msg_type, MSG_KEYDIST);
    ASSERT_EQ(h->quadrant, QUADRANT_NORTH);
    ASSERT_EQ(h->size, 4);

    // Verify session_key
    uint32_t* key_ptr = reinterpret_cast<uint32_t*>(frame_payload + sizeof(header));
    ASSERT_EQ(*key_ptr, 0xCAFEBABEu);
}

TEST(keydist_extraction_from_frame) {
    // Simulate receiving a KEYDIST frame
    uint8_t frame_payload[12];

    // Build header
    ProtocolHeader header(0, 0, 4, QUADRANT_NORTH, MSG_KEYDIST);
    std::memcpy(frame_payload, &header, sizeof(header));

    // Add session_key
    uint32_t session_key = 0x12345678;
    std::memcpy(frame_payload + sizeof(header), &session_key, sizeof(session_key));

    // Now simulate receiving and parsing
    ProtocolHeader* recv_header = reinterpret_cast<ProtocolHeader*>(frame_payload);
    ASSERT_EQ(recv_header->msg_type, MSG_KEYDIST);

    uint8_t* payload = frame_payload + sizeof(ProtocolHeader);
    uint16_t payload_size = recv_header->size;

    ASSERT_GE(payload_size, 4u);

    uint32_t recv_key;
    std::memcpy(&recv_key, payload, sizeof(uint32_t));
    ASSERT_EQ(recv_key, 0x12345678u);
}

// =============================================================================
// SECTION 6: NIC DISPATCH LOGIC TESTS (Current Implementation)
// =============================================================================

// Simulate dispatch_frame logic - CURRENT IMPLEMENTATION
// (ALL frames are filtered by quadrant, no special unicast handling)
struct DispatchResult {
    bool accepted;
    std::string reason;
};

DispatchResult simulate_dispatch_current(
    const Ethernet::Address& my_mac,
    const Ethernet::Address& frame_dst,
    Quadrant my_quadrant,
    uint8_t frame_quadrant,
    uint16_t payload_size)
{
    Ethernet::Address broadcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

    // Step 1: MAC filter
    if (frame_dst != my_mac && frame_dst != broadcast) {
        return {false, "MAC mismatch (not for me, not broadcast)"};
    }

    // Step 2: Quadrant filter (applies to ALL frames)
    if (my_quadrant != QUADRANT_NONE && payload_size >= 8) {
        if (frame_quadrant != QUADRANT_NONE &&
            frame_quadrant != static_cast<uint8_t>(my_quadrant)) {
            return {false, "Quadrant mismatch"};
        }
    }

    return {true, "Accepted"};
}

TEST(nic_dispatch_unicast_to_me_same_quadrant) {
    Ethernet::Address my_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};

    auto result = simulate_dispatch_current(my_mac, my_mac, QUADRANT_NORTH, QUADRANT_NORTH, 12);
    ASSERT_TRUE(result.accepted);
}

TEST(nic_dispatch_unicast_to_me_different_quadrant) {
    Ethernet::Address my_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};

    // With current implementation, unicast IS filtered by quadrant!
    auto result = simulate_dispatch_current(my_mac, my_mac, QUADRANT_NORTH, QUADRANT_SOUTH, 12);
    ASSERT_FALSE(result.accepted);
}

TEST(nic_dispatch_unicast_to_other) {
    Ethernet::Address my_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    Ethernet::Address other_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x11}};

    auto result = simulate_dispatch_current(my_mac, other_mac, QUADRANT_NORTH, QUADRANT_NORTH, 12);
    ASSERT_FALSE(result.accepted);
}

TEST(nic_dispatch_broadcast_same_quadrant) {
    Ethernet::Address my_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    Ethernet::Address broadcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

    auto result = simulate_dispatch_current(my_mac, broadcast, QUADRANT_NORTH, QUADRANT_NORTH, 12);
    ASSERT_TRUE(result.accepted);
}

TEST(nic_dispatch_broadcast_different_quadrant) {
    Ethernet::Address my_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    Ethernet::Address broadcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

    auto result = simulate_dispatch_current(my_mac, broadcast, QUADRANT_NORTH, QUADRANT_SOUTH, 12);
    ASSERT_FALSE(result.accepted);
}

TEST(nic_dispatch_frame_quadrant_none) {
    Ethernet::Address my_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    Ethernet::Address broadcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

    // Frame with QUADRANT_NONE should be accepted
    auto result = simulate_dispatch_current(my_mac, broadcast, QUADRANT_NORTH, QUADRANT_NONE, 12);
    ASSERT_TRUE(result.accepted);
}

TEST(nic_dispatch_receiver_quadrant_none) {
    Ethernet::Address my_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    Ethernet::Address broadcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

    // Receiver with QUADRANT_NONE should accept all
    auto result = simulate_dispatch_current(my_mac, broadcast, QUADRANT_NONE, QUADRANT_SOUTH, 12);
    ASSERT_TRUE(result.accepted);
}

TEST(nic_dispatch_small_payload) {
    Ethernet::Address my_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    Ethernet::Address broadcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

    // Payload < 8 bytes bypasses quadrant filter
    auto result = simulate_dispatch_current(my_mac, broadcast, QUADRANT_NORTH, QUADRANT_SOUTH, 4);
    ASSERT_TRUE(result.accepted);
}

TEST(nic_dispatch_exactly_8_bytes) {
    Ethernet::Address my_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    Ethernet::Address broadcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

    // Payload == 8 bytes DOES apply quadrant filter
    auto result = simulate_dispatch_current(my_mac, broadcast, QUADRANT_NORTH, QUADRANT_SOUTH, 8);
    ASSERT_FALSE(result.accepted);
}

// =============================================================================
// SECTION 6b: QUADRANT_NONE DETAILED TESTS
// =============================================================================

// Test: Unicast KEYDIST with QUADRANT_NONE should reach vehicle in ANY quadrant
TEST(keydist_quadrant_none_to_north_vehicle) {
    Ethernet::Address vehicle_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};

    // RSU sends unicast KEYDIST with QUADRANT_NONE
    auto result = simulate_dispatch_current(vehicle_mac, vehicle_mac, QUADRANT_NORTH, QUADRANT_NONE, 12);
    ASSERT_TRUE(result.accepted);
}

TEST(keydist_quadrant_none_to_south_vehicle) {
    Ethernet::Address vehicle_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};

    auto result = simulate_dispatch_current(vehicle_mac, vehicle_mac, QUADRANT_SOUTH, QUADRANT_NONE, 12);
    ASSERT_TRUE(result.accepted);
}

TEST(keydist_quadrant_none_to_east_vehicle) {
    Ethernet::Address vehicle_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};

    auto result = simulate_dispatch_current(vehicle_mac, vehicle_mac, QUADRANT_EAST, QUADRANT_NONE, 12);
    ASSERT_TRUE(result.accepted);
}

TEST(keydist_quadrant_none_to_west_vehicle) {
    Ethernet::Address vehicle_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};

    auto result = simulate_dispatch_current(vehicle_mac, vehicle_mac, QUADRANT_WEST, QUADRANT_NONE, 12);
    ASSERT_TRUE(result.accepted);
}

// Test: Broadcast with QUADRANT_NONE should reach ALL vehicles
TEST(broadcast_quadrant_none_to_all_quadrants) {
    Ethernet::Address vehicle_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};
    Ethernet::Address broadcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

    // Should be accepted by vehicles in all quadrants
    ASSERT_TRUE(simulate_dispatch_current(vehicle_mac, broadcast, QUADRANT_NORTH, QUADRANT_NONE, 12).accepted);
    ASSERT_TRUE(simulate_dispatch_current(vehicle_mac, broadcast, QUADRANT_SOUTH, QUADRANT_NONE, 12).accepted);
    ASSERT_TRUE(simulate_dispatch_current(vehicle_mac, broadcast, QUADRANT_EAST, QUADRANT_NONE, 12).accepted);
    ASSERT_TRUE(simulate_dispatch_current(vehicle_mac, broadcast, QUADRANT_WEST, QUADRANT_NONE, 12).accepted);
}

// Test: Compare QUADRANT_NONE vs specific quadrant for KEYDIST
TEST(keydist_compare_quadrant_none_vs_specific) {
    Ethernet::Address rsu_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x00}};  // RSU
    Ethernet::Address vehicle_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};  // Vehicle in SOUTH

    // RSU in NORTH sends to vehicle in SOUTH
    // With QUADRANT_NORTH in header -> REJECTED
    auto result_with_north = simulate_dispatch_current(vehicle_mac, vehicle_mac, QUADRANT_SOUTH, QUADRANT_NORTH, 12);
    ASSERT_FALSE(result_with_north.accepted);

    // With QUADRANT_NONE in header -> ACCEPTED
    auto result_with_none = simulate_dispatch_current(vehicle_mac, vehicle_mac, QUADRANT_SOUTH, QUADRANT_NONE, 12);
    ASSERT_TRUE(result_with_none.accepted);
}

// Test: Full KEYDIST frame simulation with QUADRANT_NONE
TEST(keydist_full_frame_with_quadrant_none) {
    // Construct a complete KEYDIST frame like the real code does
    Ethernet::Frame frame;
    Ethernet::Address rsu_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x00}};
    Ethernet::Address vehicle_mac{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};

    Ethernet::to_bytes(vehicle_mac, frame.dst);  // Unicast to vehicle
    Ethernet::to_bytes(rsu_mac, frame.src);
    frame.ethertype = 0x88B5;

    // Create KEYDIST payload with QUADRANT_NONE
    uint8_t payload[12];  // 8 bytes header + 4 bytes session_key
    ProtocolHeader header(0, 0, 4, QUADRANT_NONE, MSG_KEYDIST);
    std::memcpy(payload, &header, sizeof(header));

    uint32_t session_key = 0xDEADBEEF;
    std::memcpy(payload + sizeof(header), &session_key, sizeof(session_key));

    frame.set_payload(payload, sizeof(payload));

    // Verify header has QUADRANT_NONE at offset 6
    ASSERT_EQ(frame.payload[6], QUADRANT_NONE);

    // Simulate dispatch for vehicle in SOUTH quadrant
    auto result = simulate_dispatch_current(vehicle_mac, Ethernet::from_bytes(frame.dst),
                                            QUADRANT_SOUTH, frame.payload[6], frame.payload_size);
    ASSERT_TRUE(result.accepted);
}

// =============================================================================
// SECTION 7: JOIN MESSAGE TESTS
// =============================================================================
#if !KEYDIST_ONLY
TEST(join_message_construction) {
    ProtocolHeader header(100, 0, 0, QUADRANT_NORTH, MSG_JOIN);

    ASSERT_EQ(header.msg_type, MSG_JOIN);
    ASSERT_EQ(header.quadrant, QUADRANT_NORTH);
    ASSERT_EQ(header.src_port, 100);
}

TEST(join_message_all_quadrants) {
    for (uint8_t q = 1; q <= 4; q++) {
        ProtocolHeader header(100, 0, 0, q, MSG_JOIN);
        ASSERT_EQ(header.quadrant, q);
    }
}
#endif

// =============================================================================
// SECTION 8: PTP MESSAGE TESTS
// =============================================================================
#if !KEYDIST_ONLY
TEST(ptp_message_construction) {
    ProtocolHeader header(0, 0xFF, 8, QUADRANT_NORTH, MSG_PTP);
    uint64_t timestamp = 1234567890123456ULL;

    uint8_t frame_payload[16];
    std::memcpy(frame_payload, &header, sizeof(header));
    std::memcpy(frame_payload + sizeof(header), &timestamp, sizeof(timestamp));

    // Verify
    ProtocolHeader* h = reinterpret_cast<ProtocolHeader*>(frame_payload);
    ASSERT_EQ(h->msg_type, MSG_PTP);
    ASSERT_EQ(h->size, 8);

    uint64_t* ts = reinterpret_cast<uint64_t*>(frame_payload + sizeof(header));
    ASSERT_EQ(*ts, 1234567890123456ULL);
}

TEST(ptp_timestamp_precision) {
    uint64_t t1 = 1000000;  // 1 second in microseconds
    uint64_t t2 = 1000001;  // 1 second + 1 microsecond

    ASSERT_EQ(t2 - t1, 1u);

    uint64_t large_time = 86400000000ULL;  // 24 hours in microseconds
    ASSERT_EQ(large_time, 86400ULL * 1000000ULL);
}
#endif

// =============================================================================
// SECTION 9: INTEGRATION TESTS
// =============================================================================

TEST(join_keydist_flow_simulation) {
    // 1. RSU is created
    RSU rsu(0, QUADRANT_NORTH);
    ASSERT_NE(rsu.get_session_key(), 0u);

    // 2. Vehicle sends JOIN (simulated)
    uint8_t vehicle_mac[] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x14};
    uint64_t join_time = 1000000;

    // 3. RSU processes JOIN - adds member
    rsu.add_member(vehicle_mac, QUADRANT_NORTH, join_time);
    ASSERT_EQ(rsu.member_count(), 1u);
    ASSERT_TRUE(rsu.is_member(vehicle_mac));

    // 4. RSU sends KEYDIST (simulated)
    uint32_t session_key_to_send = rsu.get_session_key();

    // 5. Vehicle receives KEYDIST (simulated)
    uint32_t vehicle_session_key = session_key_to_send;
    ASSERT_EQ(vehicle_session_key, rsu.get_session_key());

    // 6. Vehicle can now verify MACs
    uint8_t payload[] = {0x01, 0x02, 0x03};
    uint32_t mac = rsu.generate_mac(1004, 2000000, 0x01, payload, sizeof(payload));

    RSU vehicle_rsu(1004, QUADRANT_NORTH);
    vehicle_rsu.set_session_key(vehicle_session_key);

    ASSERT_TRUE(vehicle_rsu.verify_mac(1004, 2000000, 0x01, payload, sizeof(payload), mac));
}

#if !KEYDIST_ONLY
TEST(multiple_vehicles_join) {
    RSU rsu(0, QUADRANT_NORTH);

    for (int i = 0; i < 10; i++) {
        uint8_t mac[] = {0x52, 0x54, 0x00, 0x12, 0x34, static_cast<uint8_t>(0x10 + i)};
        rsu.add_member(mac, QUADRANT_NORTH, 1000000 + i * 1000);
    }

    ASSERT_EQ(rsu.member_count(), 10u);

    // All should share same session_key
    uint32_t key = rsu.get_session_key();
    uint8_t payload[] = {0x01};

    for (int i = 0; i < 10; i++) {
        RSU vehicle(i, QUADRANT_NORTH);
        vehicle.set_session_key(key);

        uint32_t mac = rsu.generate_mac(i, 2000000, 0x01, payload, sizeof(payload));
        ASSERT_TRUE(vehicle.verify_mac(i, 2000000, 0x01, payload, sizeof(payload), mac));
    }
}

TEST(quadrant_change_invalidates_key) {
    RSU rsu(0, QUADRANT_NORTH);
    uint32_t key_north = rsu.get_session_key();

    // Simulate quadrant change - would regenerate key
    rsu.set_quadrant(QUADRANT_SOUTH);
    rsu.generate_session_key();
    uint32_t key_south = rsu.get_session_key();

    ASSERT_NE(key_north, key_south);
}
#endif

TEST(frame_with_header_and_keydist) {
    // Build complete frame
    Ethernet::Frame frame;
    Ethernet::Address src{{0x52, 0x54, 0x00, 0x12, 0x34, 0x10}};  // RSU
    Ethernet::Address dst{{0x52, 0x54, 0x00, 0x12, 0x34, 0x14}};  // Vehicle

    Ethernet::to_bytes(dst, frame.dst);
    Ethernet::to_bytes(src, frame.src);
    frame.ethertype = 0x88B5;

    // Protocol payload: header + session_key
    ProtocolHeader header(0, 0, 4, QUADRANT_NORTH, MSG_KEYDIST);
    uint32_t session_key = 0xDEADBEEF;

    uint8_t protocol_payload[12];
    std::memcpy(protocol_payload, &header, sizeof(header));
    std::memcpy(protocol_payload + sizeof(header), &session_key, sizeof(session_key));

    frame.set_payload(protocol_payload, sizeof(protocol_payload));

    // Verify frame
    ASSERT_EQ(frame.payload_size, 12);

    ProtocolHeader* h = reinterpret_cast<ProtocolHeader*>(frame.payload);
    ASSERT_EQ(h->msg_type, MSG_KEYDIST);
    ASSERT_EQ(h->quadrant, QUADRANT_NORTH);

    uint32_t* key = reinterpret_cast<uint32_t*>(frame.payload + sizeof(ProtocolHeader));
    ASSERT_EQ(*key, 0xDEADBEEFu);
}

TEST(keydist_rsu_protocol_nic_to_vehicle) {
    TestBus bus;

    Ethernet::Address rsu_mac{{0x52,0x54,0x00,0x12,0x34,0x00}};
    Ethernet::Address car_mac{{0x52,0x54,0x00,0x12,0x34,0x10}};

    StubRawEngine rsu_raw(&bus, rsu_mac);
    StubSharedEngine rsu_sh;
    StubRawEngine car_raw(&bus, car_mac);
    StubSharedEngine car_sh;

    NIC<StubRawEngine, StubSharedEngine> rsu_nic(rsu_raw, rsu_sh, true, QUADRANT_NORTH);
    NIC<StubRawEngine, StubSharedEngine> car_nic(car_raw, car_sh, false, QUADRANT_NORTH);

    ASSERT_TRUE(rsu_nic.open());
    ASSERT_TRUE(car_nic.open());

    RSU rsu(0, QUADRANT_NORTH);

    Protocol<NIC<StubRawEngine, StubSharedEngine>> rsu_proto(&rsu_nic, &rsu, 1000);
    Protocol<NIC<StubRawEngine, StubSharedEngine>> car_proto(&car_nic, 1);

    auto from = Protocol<NIC<StubRawEngine, StubSharedEngine>>::Address(rsu_nic.address(), 0);
    auto to   = Protocol<NIC<StubRawEngine, StubSharedEngine>>::Address(car_nic.address(), 0);

    uint32_t key = rsu.get_session_key();
    int sent = rsu_proto.send(from, to, &key, sizeof(key), Protocol<NIC<StubRawEngine, StubSharedEngine>>::MSG_KEYDIST);
    ASSERT_GE(sent, 0);

    Protocol<NIC<StubRawEngine, StubSharedEngine>>::Address sender;
    uint8_t payload[4];
    int recvd = car_proto.receive(&sender, payload, sizeof(payload), 0);
    ASSERT_EQ(recvd, 4);

    uint32_t key_recv;
    std::memcpy(&key_recv, payload, 4);
    ASSERT_EQ(key_recv, key);

    car_proto.receive_session_key(key_recv, QUADRANT_NORTH);
    ASSERT_EQ(car_proto.get_session_key(), key_recv);
}

TEST(keydist_car_to_car_unicast_same_quadrant) {
    TestBus bus;

    Ethernet::Address carA_mac{{0x52,0x54,0x00,0x12,0x34,0x21}};
    Ethernet::Address carB_mac{{0x52,0x54,0x00,0x12,0x34,0x22}};

    StubRawEngine carA_raw(&bus, carA_mac);
    StubSharedEngine carA_sh;
    StubRawEngine carB_raw(&bus, carB_mac);
    StubSharedEngine carB_sh;

    NIC<StubRawEngine, StubSharedEngine> carA_nic(carA_raw, carA_sh, false, QUADRANT_SOUTH);
    NIC<StubRawEngine, StubSharedEngine> carB_nic(carB_raw, carB_sh, false, QUADRANT_SOUTH);

    ASSERT_TRUE(carA_nic.open());
    ASSERT_TRUE(carB_nic.open());

    Protocol<NIC<StubRawEngine, StubSharedEngine>> carA_proto(&carA_nic, 101);
    Protocol<NIC<StubRawEngine, StubSharedEngine>> carB_proto(&carB_nic, 102);

    auto from = Protocol<NIC<StubRawEngine, StubSharedEngine>>::Address(carA_nic.address(), 0);
    auto to   = Protocol<NIC<StubRawEngine, StubSharedEngine>>::Address(carB_nic.address(), 0);

    uint32_t key = 0xA1B2C3D4;
    int sent = carA_proto.send(from, to, &key, sizeof(key), Protocol<NIC<StubRawEngine, StubSharedEngine>>::MSG_KEYDIST);
    ASSERT_GE(sent, 0);

    Protocol<NIC<StubRawEngine, StubSharedEngine>>::Address sender;
    uint8_t payload[4];
    int recvd = carB_proto.receive(&sender, payload, sizeof(payload), 0);
    ASSERT_EQ(recvd, 4);

    uint32_t key_recv;
    std::memcpy(&key_recv, payload, 4);
    ASSERT_EQ(key_recv, key);

    carB_proto.receive_session_key(key_recv, QUADRANT_SOUTH);
    ASSERT_EQ(carB_proto.get_session_key(), key_recv);
}

TEST(keydist_car_to_car_quadrant_none_different_quadrant) {
    TestBus bus;

    Ethernet::Address carA_mac{{0x52,0x54,0x00,0x12,0x34,0x31}};
    Ethernet::Address carB_mac{{0x52,0x54,0x00,0x12,0x34,0x32}};

    StubRawEngine carA_raw(&bus, carA_mac);
    StubSharedEngine carA_sh;
    StubRawEngine carB_raw(&bus, carB_mac);
    StubSharedEngine carB_sh;

    NIC<StubRawEngine, StubSharedEngine> carA_nic(carA_raw, carA_sh, false, QUADRANT_NONE);
    NIC<StubRawEngine, StubSharedEngine> carB_nic(carB_raw, carB_sh, false, QUADRANT_EAST);

    ASSERT_TRUE(carA_nic.open());
    ASSERT_TRUE(carB_nic.open());

    Protocol<NIC<StubRawEngine, StubSharedEngine>> carA_proto(&carA_nic, 201);
    Protocol<NIC<StubRawEngine, StubSharedEngine>> carB_proto(&carB_nic, 202);

    auto from = Protocol<NIC<StubRawEngine, StubSharedEngine>>::Address(carA_nic.address(), 0);
    auto to   = Protocol<NIC<StubRawEngine, StubSharedEngine>>::Address(carB_nic.address(), 0);

    uint32_t key = 0xDEADBEEF;
    int sent = carA_proto.send(from, to, &key, sizeof(key), Protocol<NIC<StubRawEngine, StubSharedEngine>>::MSG_KEYDIST);
    ASSERT_GE(sent, 0);

    Protocol<NIC<StubRawEngine, StubSharedEngine>>::Address sender;
    uint8_t payload[4];
    int recvd = carB_proto.receive(&sender, payload, sizeof(payload), 0);
    ASSERT_EQ(recvd, 4);

    uint32_t key_recv;
    std::memcpy(&key_recv, payload, 4);
    ASSERT_EQ(key_recv, key);

    carB_proto.receive_session_key(key_recv, QUADRANT_EAST);
    ASSERT_EQ(carB_proto.get_session_key(), key_recv);
}

// =============================================================================
// MAIN
// =============================================================================

int main() {
    std::cout << "========================================" << std::endl;
    std::cout << "   P6 UNIT TESTS - ENHANCED" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << std::endl;

    // Tests are run automatically via static initialization

    std::cout << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "   TEST RESULTS" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "Passed: " << tests_passed << std::endl;
    std::cout << "Failed: " << tests_failed << std::endl;

    if (tests_failed > 0) {
        std::cout << std::endl;
        std::cout << "Failed tests:" << std::endl;
        for (const auto& name : failed_tests) {
            std::cout << "  - " << name << std::endl;
        }
        std::cout << std::endl;
        std::cout << "*** SOME TESTS FAILED ***" << std::endl;
        return 1;
    } else {
        std::cout << std::endl;
        std::cout << "*** ALL TESTS PASSED ***" << std::endl;
        return 0;
    }
}
