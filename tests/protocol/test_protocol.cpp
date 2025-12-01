#include <iostream>
#include <thread>
#include <chrono>
#include <sstream>
#include <iomanip>
#include <cstring>
#include "../../includes/ethernet.h"
#include "../../includes/engines.h"
#include "../../includes/nic.h"
#include "../../includes/protocol.h"

std::string mac_to_string(const Ethernet::Address& mac) {
    std::ostringstream ss;
    ss << std::hex << std::uppercase << std::setfill('0');
    for (int i = 0; i < 6; ++i) {
        if (i > 0) ss << ":";
        ss << std::setw(2) << static_cast<int>(mac.bytes[i]);
    }
    return ss.str();
}

int main()
{
    std::cout << "========================================\n";
    std::cout << "        TESTE PROTOCOL LAYER\n";
    std::cout << "========================================\n";

    // Setup singletons
    using NicType = NIC<MockRawEngine, MockSharedEngine>;
    using MyProtocol = Protocol<NicType>;

    auto my_mac = NicType::address();
    std::cout << "MAC da NIC: " << mac_to_string(my_mac) << "\n";
    std::cout << "Protocol MTU: " << MyProtocol::MTU << " bytes\n";
    std::cout << "Header Size: " << sizeof(MyProtocol::Header) << " bytes\n";
    std::cout << "Protocol Number: 0x" << std::hex << MyProtocol::PROTOCOL_NUMBER << std::dec << "\n";
    std::cout << "========================================\n";

    NicType::open();

    // Anexa Protocol à NIC singleton
    MyProtocol::attach();

    // ==========================================
    // TESTE 1: SEND LOCAL
    // ==========================================
    std::cout << "\n=== TESTE 1: PROTOCOL SEND ===\n";

    // Cria endereço de destino: MAC remoto + porta 200
    Ethernet::Address remote_mac({0x11, 0x22, 0x33, 0x44, 0x55, 0x66});
    MyProtocol::Address remote_addr(remote_mac);  // porta = 0x66 = 102

    std::cout << "Enviando para: " << mac_to_string(remote_addr.paddr)
              << ":port=" << remote_addr.port << "\n";

    const char* data = "Hello Protocol Layer!";
    int result = MyProtocol::send(remote_addr, data, std::strlen(data));

    std::cout << "Resultado send(): " << result << " bytes\n";

    std::cout << "\n========================================\n";
    std::cout << "      TESTE PROTOCOL CONCLUÍDO\n";
    std::cout << "  Singleton pattern + Port addressing\n";
    std::cout << "  Header: src_port + dst_port + size + checksum\n";
    std::cout << "  NIC creates frames internally\n";
    std::cout << "========================================\n";

    MyProtocol::detach();
    NicType::close();
    return 0;
}