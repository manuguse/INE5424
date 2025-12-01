#include <iostream>
#include <iomanip>
#include <sstream>
#include <thread>
#include <chrono>
#include "../../includes/ethernet.h"
#include "../../includes/engines.h"
#include "../../includes/nic.h"
#include "../../includes/protocol.h"

std::string mac_to_string(const Ethernet::Address& mac) {
    std::stringstream ss;
    ss << std::hex << std::uppercase << std::setfill('0');
    for (int i = 0; i < 6; ++i) {
        if (i > 0) ss << ":";
        ss << std::setw(2) << static_cast<int>(mac.bytes[i]);
    }
    return ss.str();
}

int main()
{
    // ==========================================
    // SETUP: NIC Singleton compartilhada no carro
    // ==========================================
    using NicType = NIC<MockRawEngine, MockSharedEngine>;
    using MyProtocol = Protocol<NicType>;

    auto my_mac = NicType::address();

    std::cout << "========================================\n";
    std::cout << "     TESTE PROTOCOL SINGLETON\n";
    std::cout << "========================================\n";
    std::cout << "Carro MAC: " << mac_to_string(my_mac) << "\n";
    std::cout << "Protocol MTU: " << MyProtocol::MTU << " bytes\n";
    std::cout << "Protocol Number: 0x" << std::hex << MyProtocol::PROTOCOL_NUMBER << std::dec << "\n";
    std::cout << "========================================\n";

    NicType::open();

    // Múltiplas aplicações no mesmo carro usam portas diferentes
    const unsigned int APP1_PORT = 100;  // Aplicação 1 (ex: navegação)
    const unsigned int APP2_PORT = 200;  // Aplicação 2 (ex: entretenimento)

    // Anexa protocol singleton à NIC singleton
    MyProtocol::attach();

    const char msg[] = "Hello from Protocol Layer!";

    // ==========================================
    // CENÁRIO 1: LOOPBACK (app para app no mesmo carro)
    // ==========================================
    std::cout << "\n=== CENÁRIO 1: PROTOCOL LOOPBACK ===\n";
    std::cout << "Component 01 sends to itself\n";
    MyProtocol::Address self_addr(my_mac);  // porta = último byte do MAC
    std::cout << "Destino: " << mac_to_string(my_mac) << ":port=" << self_addr.port << " (auto from MAC)\n";
    std::cout << "Esperado: SHARED (loopback)\n";
    int result1 = MyProtocol::send(self_addr, msg, sizeof(msg));
    std::cout << "Resultado: " << result1 << " bytes enviados\n";

    // ==========================================
    // CENÁRIO 2: UNICAST COMPONENTE DIFERENTE MESMO CARRO
    // ==========================================
    std::cout << "\n=== CENÁRIO 2: COMPONENT 01 -> COMPONENT 02 ===\n";
    Ethernet::Address component2_mac({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x02}); // Component 02
    MyProtocol::Address comp2_addr(component2_mac);  // porta = 2 (auto from MAC)
    std::cout << "Component 01 sends to Component 02 (same car)\n";
    std::cout << "Destino: " << mac_to_string(component2_mac) << ":port=" << comp2_addr.port << " (auto from MAC)\n";
    std::cout << "Esperado: SHARED (same VM, different component)\n";
    int result2 = MyProtocol::send(comp2_addr, msg, sizeof(msg));
    std::cout << "Resultado: " << result2 << " bytes enviados\n";

    // ==========================================
    // CENÁRIO 3: UNICAST OUTRO CARRO MESMA VM
    // ==========================================
    std::cout << "\n=== CENÁRIO 3: DIFFERENT COMPONENT SAME VM ===\n";
    Ethernet::Address same_vm_mac({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x88}); // Component 136
    MyProtocol::Address same_vm_addr(same_vm_mac);  // porta = 0x88 = 136
    std::cout << "Component 01 sends to Component 136 (same VM)\n";
    std::cout << "Destino: " << mac_to_string(same_vm_mac) << ":port=" << same_vm_addr.port << " (auto from MAC)\n";
    std::cout << "VM ID igual: " << mac_to_string(same_vm_mac).substr(0, 14) << "\n";
    std::cout << "Esperado: SHARED (mesma VM)\n";
    int result3 = MyProtocol::send(same_vm_addr, msg, sizeof(msg));
    std::cout << "Resultado: " << result3 << " bytes enviados\n";

    // ==========================================
    // CENÁRIO 4: BROADCAST LOCAL VM
    // ==========================================
    std::cout << "\n=== CENÁRIO 4: PROTOCOL BROADCAST LOCAL VM ===\n";
    Ethernet::Address vm_broadcast({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0xFF});
    MyProtocol::Address vm_broadcast_addr(vm_broadcast);  // porta = 0xFF = 255
    std::cout << "Component 01 broadcasts to all components in VM\n";
    std::cout << "Destino: " << mac_to_string(vm_broadcast) << ":port=" << vm_broadcast_addr.port << " (auto from MAC)\n";
    std::cout << "VM ID igual: " << mac_to_string(vm_broadcast).substr(0, 14) << "\n";
    std::cout << "Esperado: SHARED (broadcast local)\n";
    int result4 = MyProtocol::send(vm_broadcast_addr, msg, sizeof(msg));
    std::cout << "Resultado: " << result4 << " bytes enviados\n";

    // ==========================================
    // CENÁRIO 5: UNICAST CARRO REMOTO
    // ==========================================
    std::cout << "\n=== CENÁRIO 5: PROTOCOL CARRO REMOTO ===\n";
    Ethernet::Address remote_mac({0x11, 0x22, 0x33, 0x44, 0x55, 0x78});
    MyProtocol::Address remote_addr(remote_mac);  // porta = 0x78 = 120
    std::cout << "Component 01 sends to remote VM component\n";
    std::cout << "Destino: " << mac_to_string(remote_mac) << ":port=" << remote_addr.port << " (auto from MAC)\n";
    std::cout << "VM ID diferente: " << mac_to_string(remote_mac).substr(0, 14) << "\n";
    std::cout << "Esperado: RAW (VM remota)\n";
    int result5 = MyProtocol::send(remote_addr, msg, sizeof(msg));
    std::cout << "Resultado: " << result5 << " bytes enviados\n";

    // ==========================================
    // CENÁRIO 6: BROADCAST GLOBAL
    // ==========================================
    std::cout << "\n=== CENÁRIO 6: PROTOCOL BROADCAST GLOBAL ===\n";
    auto global_broadcast = Ethernet::Address::broadcast();
    MyProtocol::Address global_broadcast_addr(global_broadcast);  // porta = 0xFF = 255
    std::cout << "Component 01 broadcasts globally to all VMs\n";
    std::cout << "Destino: " << mac_to_string(global_broadcast) << ":port=" << global_broadcast_addr.port << " (auto from MAC)\n";
    std::cout << "VM ID: FF:FF:FF:FF:FF (global)\n";
    std::cout << "Esperado: RAW (broadcast global)\n";
    int result6 = MyProtocol::send(global_broadcast_addr, msg, sizeof(msg));
    std::cout << "Resultado: " << result6 << " bytes enviados\n";

    std::cout << "\n========================================\n";
    std::cout << "     TESTE PROTOCOL SEND CONCLUÍDO\n";
    std::cout << " 1 Carro = 1 NIC = Múltiplas Apps (portas)\n";
    std::cout << " API: Protocol::send(addr, data, size)\n";
    std::cout << " Singleton pattern + Port addressing\n";
    std::cout << "========================================\n";

    MyProtocol::detach();
    NicType::close();
    return 0;
}