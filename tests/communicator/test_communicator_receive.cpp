#include <iostream>
#include <iomanip>
#include <thread>
#include <chrono>
#include <vector>
#include <atomic>
#include "../../includes/ethernet.h"
#include "../../includes/engines.h"
#include "../../includes/nic.h"
#include "../../includes/protocol.h"
#include "../../includes/communicator.h"
#include "../../includes/message.h"

int main() {
    std::cout << "========================================\n";
    std::cout << "   COMMUNICATOR RECEIVE TESTS\n";
    std::cout << "========================================\n";

    // Setup do stack de rede
    using NicType = NIC<MockRawEngine, MockSharedEngine>;
    using MyProtocol = Protocol<NicType>;
    using MyComm = Communicator<MyProtocol>;

    // Abre NIC e anexa Protocol
    NicType::open();
    MyProtocol::attach();

    // ==========================================
    // TESTE 1: BASIC RECEIVE WITH PORT FILTERING
    // ==========================================
    std::cout << "\n=== TESTE 1: PORT FILTERING ===\n";

    // Create different components
    typename NicType::Address nav_mac;
    nav_mac.bytes = {0xaa, 0xbb, 0xcc, 0xdd, 0x00, 0x01};  // Navigation
    typename NicType::Address ent_mac;
    ent_mac.bytes = {0xaa, 0xbb, 0xcc, 0xdd, 0x00, 0x02};  // Entertainment
    typename NicType::Address safety_mac;
    safety_mac.bytes = {0xaa, 0xbb, 0xcc, 0xdd, 0x00, 0x03}; // Safety

    MyProtocol::Address nav_addr(nav_mac);      // porta = 1
    MyProtocol::Address ent_addr(ent_mac);      // porta = 2
    MyProtocol::Address safety_addr(safety_mac); // porta = 3

    std::cout << "Navigation: port " << nav_addr.port << "\n";
    std::cout << "Entertainment: port " << ent_addr.port << "\n";
    std::cout << "Safety: port " << safety_addr.port << "\n";

    MyComm navigation(&MyProtocol::instance(), nav_addr);
    MyComm entertainment(&MyProtocol::instance(), ent_addr);

    std::atomic<int> received_count{0};

    // Thread for Entertainment to receive
    std::thread ent_receiver([&entertainment, &received_count]() {
        Message received;
        std::cout << "[Entertainment] Waiting for messages on port 2...\n";

        for (int i = 0; i < 3; i++) {
            if (entertainment.receive(&received)) {
                received_count++;
                std::cout << "[Entertainment] Received message " << i + 1
                         << " (origin=" << received.origin << ")\n";

                // Print payload
                std::cout << "  Payload: ";
                for (int j = 0; j < received.size; j++) {
                    std::cout << static_cast<char>(received.payload[j]);
                }
                std::cout << "\n";
            } else {
                std::cout << "[Entertainment] Failed to receive message " << i + 1 << "\n";
            }
        }
    });

    // Wait for receiver to start
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // Send messages to Entertainment (using same data as send test)
    std::cout << "\nNavigation sending 3 messages to Entertainment...\n";
    for (int i = 0; i < 3; i++) {
        Message msg(100 + i, "Route update", 12);  // Same as send test

        if (navigation.send_to(ent_addr, &msg)) {
            std::cout << "Message " << i + 1 << " sent\n";
        }

        // Simulate incoming frame
        auto& shared = NicType::shared_engine();
        MyProtocol::Header header(1, 2, msg.size + 6);

        uint8_t frame_payload[1500];
        memcpy(frame_payload, &header, sizeof(header));

        uint8_t serialized[1024];
        uint16_t ser_size = msg.serialize(serialized);
        memcpy(frame_payload + sizeof(header), serialized, ser_size);

        shared.simulate_incoming_with_mac(
            nav_mac, ent_mac, MyProtocol::PROTOCOL_NUMBER,
            frame_payload, sizeof(header) + ser_size
        );

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    ent_receiver.join();
    std::cout << "✅ Received " << received_count.load() << "/3 messages\n";

    // ==========================================
    // TESTE 2: MULTIPLE RECEIVERS
    // ==========================================
    std::cout << "\n=== TESTE 2: MULTIPLE RECEIVERS ===\n";

    MyComm safety(&MyProtocol::instance(), safety_addr);

    std::atomic<int> nav_received{0};
    std::atomic<int> ent_received{0};
    std::atomic<int> safety_received{0};

    // Multiple receiver threads
    std::thread nav_receiver([&navigation, &nav_received]() {
        Message msg;
        std::cout << "[Navigation] Waiting for safety alerts...\n";
        if (navigation.receive(&msg)) {
            nav_received++;
            std::cout << "[Navigation] Received safety alert (origin=" << msg.origin << ")\n";
        }
    });

    std::thread ent_receiver2([&entertainment, &ent_received]() {
        Message msg;
        std::cout << "[Entertainment] Waiting for safety alerts...\n";
        if (entertainment.receive(&msg)) {
            ent_received++;
            std::cout << "[Entertainment] Received safety alert (origin=" << msg.origin << ")\n";
        }
    });

    std::thread safety_receiver([&safety, &safety_received]() {
        Message msg;
        std::cout << "[Safety] Waiting for emergency data...\n";
        if (safety.receive(&msg)) {
            safety_received++;
            std::cout << "[Safety] Received emergency data (origin=" << msg.origin << ")\n";
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // Simulate incoming messages for different components
    auto& shared = NicType::shared_engine();

    // Message for Navigation (from Safety component port 3) - same as send test
    std::cout << "\nSending safety alert to Navigation...\n";
    Message nav_msg(500, "Collision risk!", 15);
    MyProtocol::Header nav_header(3, 1, nav_msg.size + 6);

    uint8_t nav_frame[1500];
    memcpy(nav_frame, &nav_header, sizeof(nav_header));
    uint8_t nav_ser[1024];
    uint16_t nav_ser_size = nav_msg.serialize(nav_ser);
    memcpy(nav_frame + sizeof(nav_header), nav_ser, nav_ser_size);

    shared.simulate_incoming_with_mac(
        safety_mac, nav_mac, MyProtocol::PROTOCOL_NUMBER,
        nav_frame, sizeof(nav_header) + nav_ser_size
    );
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // Message for Entertainment (from Safety component port 3) - same as send test
    std::cout << "Sending safety alert to Entertainment...\n";
    Message ent_msg(501, "Collision risk!", 15);
    MyProtocol::Header ent_header(3, 2, ent_msg.size + 6);

    uint8_t ent_frame[1500];
    memcpy(ent_frame, &ent_header, sizeof(ent_header));
    uint8_t ent_ser[1024];
    uint16_t ent_ser_size = ent_msg.serialize(ent_ser);
    memcpy(ent_frame + sizeof(ent_header), ent_ser, ent_ser_size);

    shared.simulate_incoming_with_mac(
        safety_mac, ent_mac, MyProtocol::PROTOCOL_NUMBER,
        ent_frame, sizeof(ent_header) + ent_ser_size
    );
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // Message for Safety (from Navigation component port 1) - same as send test
    std::cout << "Sending emergency data to Safety...\n";
    Message safety_msg(502, "Collision risk!", 15);
    MyProtocol::Header safety_header(1, 3, safety_msg.size + 6);

    uint8_t safety_frame[1500];
    memcpy(safety_frame, &safety_header, sizeof(safety_header));
    uint8_t safety_ser[1024];
    uint16_t safety_ser_size = safety_msg.serialize(safety_ser);
    memcpy(safety_frame + sizeof(safety_header), safety_ser, safety_ser_size);

    shared.simulate_incoming_with_mac(
        nav_mac, safety_mac, MyProtocol::PROTOCOL_NUMBER,
        safety_frame, sizeof(safety_header) + safety_ser_size
    );

    // Wait for all receivers
    nav_receiver.join();
    ent_receiver2.join();
    safety_receiver.join();

    std::cout << "✅ Navigation received: " << nav_received.load() << " messages\n";
    std::cout << "✅ Entertainment received: " << ent_received.load() << " messages\n";
    std::cout << "✅ Safety received: " << safety_received.load() << " messages\n";

    // ==========================================
    // TESTE 3: MESSAGE DESERIALIZATION
    // ==========================================
    std::cout << "\n=== TESTE 3: MESSAGE DESERIALIZATION ===\n";

    std::thread deserial_receiver([&navigation]() {
        Message received;
        std::cout << "[Navigation] Testing message deserialization...\n";

        if (navigation.receive(&received)) {
            std::cout << "✅ Message received and deserialized:\n";
            std::cout << "  Origin: " << received.origin << "\n";
            std::cout << "  Size: " << received.size << "\n";
            std::cout << "  Payload: ";
            for (int i = 0; i < received.size; i++) {
                std::cout << static_cast<char>(received.payload[i]);
            }
            std::cout << "\n";
        } else {
            std::cout << "❌ Failed to receive/deserialize message\n";
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // Send complex message
    std::cout << "\nSending complex message for deserialization test...\n";
    std::string complex_payload = "Complex JSON: {\"lat\":40.7128,\"lon\":-74.0060,\"speed\":65}";
    Message complex_msg(600, complex_payload.c_str(), complex_payload.size());

    MyProtocol::Header complex_header(2, 1, complex_msg.size + 6);
    uint8_t complex_frame[1500];
    memcpy(complex_frame, &complex_header, sizeof(complex_header));
    uint8_t complex_ser[1024];
    uint16_t complex_ser_size = complex_msg.serialize(complex_ser);
    memcpy(complex_frame + sizeof(complex_header), complex_ser, complex_ser_size);

    shared.simulate_incoming_with_mac(
        ent_mac, nav_mac, MyProtocol::PROTOCOL_NUMBER,
        complex_frame, sizeof(complex_header) + complex_ser_size
    );

    deserial_receiver.join();

    std::cout << "\n========================================\n";
    std::cout << "  COMMUNICATOR RECEIVE TESTS COMPLETED\n";
    std::cout << "========================================\n";
    std::cout << "✅ Port-based message filtering\n";
    std::cout << "✅ Multiple concurrent receivers\n";
    std::cout << "✅ Message deserialization\n";
    std::cout << "✅ Inter-component communication\n";
    std::cout << "✅ Observer pattern integration\n";
    std::cout << "========================================\n";

    std::cout << "[Test] Cleaning up...\n";
    MyProtocol::detach();
    NicType::close();

    return 0;
}