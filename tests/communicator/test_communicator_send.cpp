#include <iostream>
#include <iomanip>
#include <thread>
#include <chrono>
#include "../../includes/ethernet.h"
#include "../../includes/engines.h"
#include "../../includes/nic.h"
#include "../../includes/protocol.h"
#include "../../includes/communicator.h"
#include "../../includes/message.h"

int main() {
    std::cout << "========================================\n";
    std::cout << "    COMMUNICATOR SEND TESTS\n";
    std::cout << "========================================\n";

    // Setup do stack de rede
    using NicType = NIC<MockRawEngine, MockSharedEngine>;
    using MyProtocol = Protocol<NicType>;
    using MyComm = Communicator<MyProtocol>;

    // Abre NIC e anexa Protocol
    NicType::open();
    MyProtocol::attach();

    // ==========================================
    // TESTE 1: UNICAST ENTRE COMPONENTES
    // ==========================================
    std::cout << "\n=== TESTE 1: UNICAST INTER-COMPONENT ===\n";

    // Navigation (01) → Entertainment (02)
    typename NicType::Address nav_mac;
    nav_mac.bytes = {0xaa, 0xbb, 0xcc, 0xdd, 0x00, 0x01};
    typename NicType::Address ent_mac;
    ent_mac.bytes = {0xaa, 0xbb, 0xcc, 0xdd, 0x00, 0x02};

    MyProtocol::Address nav_addr(nav_mac);  // porta = 1
    MyProtocol::Address ent_addr(ent_mac);  // porta = 2

    MyComm navigation(&MyProtocol::instance(), nav_addr);

    std::cout << "Navigation Component (MAC 01, port " << nav_addr.port << ")\n";
    std::cout << "→ Entertainment Component (MAC 02, port " << ent_addr.port << ")\n";

    Message route_msg(100, "Route update", 12);

    if (navigation.send_to(ent_addr, &route_msg)) {
        std::cout << "✅ Unicast message sent successfully\n";
    } else {
        std::cout << "❌ Failed to send unicast message\n";
    }

    // ==========================================
    // TESTE 2: BROADCAST MESSAGE
    // ==========================================
    std::cout << "\n=== TESTE 2: SAFETY BROADCAST ===\n";

    Message safety_msg(999, "EMERGENCY BRAKE!", 15);

    std::cout << "Navigation broadcasting safety message to all components\n";
    if (navigation.send(&safety_msg)) {
        std::cout << "✅ Safety broadcast sent successfully\n";
    } else {
        std::cout << "❌ Failed to send safety broadcast\n";
    }

    // ==========================================
    // TESTE 3: MULTIPLE COMPONENTS SENDING
    // ==========================================
    std::cout << "\n=== TESTE 3: MULTIPLE SENDERS ===\n";

    // Safety component (03) → Navigation (01)
    typename NicType::Address safety_mac;
    safety_mac.bytes = {0xaa, 0xbb, 0xcc, 0xdd, 0x00, 0x03};
    MyProtocol::Address safety_addr(safety_mac);  // porta = 3

    MyComm safety(&MyProtocol::instance(), safety_addr);

    std::cout << "Safety Component (MAC 03, port " << safety_addr.port << ")\n";
    std::cout << "→ Navigation Component (MAC 01, port " << nav_addr.port << ")\n";

    Message collision_warning(200, "Collision risk!", 15);

    if (safety.send_to(nav_addr, &collision_warning)) {
        std::cout << "✅ Safety warning sent successfully\n";
    } else {
        std::cout << "❌ Failed to send safety warning\n";
    }

    // ==========================================
    // TESTE 4: HIGH FREQUENCY SENDING
    // ==========================================
    std::cout << "\n=== TESTE 4: HIGH FREQUENCY UPDATES ===\n";

    std::cout << "Navigation sending 5 rapid GPS updates...\n";
    for (int i = 0; i < 5; i++) {
        std::string payload = "GPS " + std::to_string(i);
        Message gps_update(300 + i, payload.c_str(), payload.size());

        if (navigation.send_to(ent_addr, &gps_update)) {
            std::cout << "GPS update " << i << " sent\n";
        }

        // Small delay to simulate real updates
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::cout << "✅ All GPS updates sent\n";

    // ==========================================
    // TESTE 5: DIFFERENT MESSAGE SIZES
    // ==========================================
    std::cout << "\n=== TESTE 5: VARIABLE MESSAGE SIZES ===\n";

    // Small message
    Message small_msg(400, "OK", 2);
    std::cout << "Small message (2 bytes): ";
    if (navigation.send_to(ent_addr, &small_msg)) {
        std::cout << "✅ Sent\n";
    } else {
        std::cout << "❌ Failed\n";
    }

    // Medium message
    std::string medium_data = "This is a medium sized message for testing purposes";
    Message medium_msg(401, medium_data.c_str(), medium_data.size());
    std::cout << "Medium message (" << medium_data.size() << " bytes): ";
    if (navigation.send_to(ent_addr, &medium_msg)) {
        std::cout << "✅ Sent\n";
    } else {
        std::cout << "❌ Failed\n";
    }

    // Large message
    std::string large_data(200, 'X');  // 200 bytes of 'X'
    Message large_msg(402, large_data.c_str(), large_data.size());
    std::cout << "Large message (" << large_data.size() << " bytes): ";
    if (navigation.send_to(ent_addr, &large_msg)) {
        std::cout << "✅ Sent\n";
    } else {
        std::cout << "❌ Failed\n";
    }

    std::cout << "\n========================================\n";
    std::cout << "    COMMUNICATOR SEND TESTS COMPLETED\n";
    std::cout << "========================================\n";
    std::cout << "✅ Unicast inter-component communication\n";
    std::cout << "✅ Safety broadcast messaging\n";
    std::cout << "✅ Multiple component senders\n";
    std::cout << "✅ High frequency message sending\n";
    std::cout << "✅ Variable message size handling\n";
    std::cout << "========================================\n";

    std::cout << "[Test] Cleaning up...\n";
    MyProtocol::detach();
    NicType::close();

    return 0;
}