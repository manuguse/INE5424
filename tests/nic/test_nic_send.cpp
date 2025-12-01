#include <iostream>
#include <iomanip>
#include <sstream>
#include "../../includes/ethernet.h"
#include "../../includes/engines.h"
#include "../../includes/nic.h"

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
    using NicType = NIC<MockRawEngine, MockSharedEngine>;

    // NIC singleton compartilhada por todos os processos do carro
    auto my_mac = NicType::address();

    std::cout << "========================================\n";
    std::cout << "     TESTE ROTEAMENTO NIC SINGLETON\n";
    std::cout << "========================================\n";
    std::cout << "Carro MAC: " << mac_to_string(my_mac) << "\n";
    std::cout << "VM ID (primeiros 5 bytes): " << mac_to_string(my_mac).substr(0, 14) << "\n";
    std::cout << "Carro ID (último byte): " << mac_to_string(my_mac).substr(15) << "\n";
    std::cout << "========================================\n";

    NicType::open();

    const char msg[] = "HELLO FROM UPPER LAYER";

    // ==========================================
    // CENÁRIO 1: LOOPBACK (mesmo carro)
    // ==========================================
    std::cout << "\n=== CENÁRIO 1: LOOPBACK ===\n";
    std::cout << "Destino: " << mac_to_string(my_mac) << " (meu carro)\n";
    std::cout << "Esperado: SHARED (loopback)\n";

    int result1 = NicType::send(my_mac, my_mac, Ethernet::PROTOCOL_TEST, msg, sizeof(msg));
    std::cout << "Resultado: " << result1 << " bytes\n";

    // ==========================================
    // CENÁRIO 2: UNICAST OUTRO PROCESSO MESMA VM
    // ==========================================
    std::cout << "\n=== CENÁRIO 2: UNICAST OUTRO PROCESSO MESMA VM ===\n";
    Ethernet::Address same_vm({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x02}); // processo 02
    std::cout << "Destino: " << mac_to_string(same_vm) << " (outro processo mesma VM)\n";
    std::cout << "VM ID igual: " << mac_to_string(same_vm).substr(0, 14) << "\n";
    std::cout << "Process ID diferente: " << mac_to_string(same_vm).substr(15) << "\n";
    std::cout << "Esperado: SHARED (mesma VM)\n";

    int result2 = NicType::send(my_mac, same_vm, Ethernet::PROTOCOL_TEST, msg, sizeof(msg));
    std::cout << "Resultado: " << result2 << " bytes\n";

    // ==========================================
    // CENÁRIO 3: BROADCAST LOCAL VM
    // ==========================================
    std::cout << "\n=== CENÁRIO 3: BROADCAST LOCAL VM ===\n";
    Ethernet::Address vm_broadcast({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0xFF});
    std::cout << "Destino: " << mac_to_string(vm_broadcast) << " (todos processos da VM)\n";
    std::cout << "VM ID igual: " << mac_to_string(vm_broadcast).substr(0, 14) << "\n";
    std::cout << "Esperado: SHARED (broadcast local)\n";

    int result3 = NicType::send(my_mac, vm_broadcast, Ethernet::PROTOCOL_TEST, msg, sizeof(msg));
    std::cout << "Resultado: " << result3 << " bytes\n";

    // ==========================================
    // CENÁRIO 4: UNICAST PROCESSO REMOTO
    // ==========================================
    std::cout << "\n=== CENÁRIO 4: UNICAST PROCESSO REMOTO ===\n";
    Ethernet::Address remote({0x11, 0x22, 0x33, 0x44, 0x55, 0x03}); // processo 03 em VM diferente
    std::cout << "Destino: " << mac_to_string(remote) << " (processo em VM diferente)\n";
    std::cout << "VM ID diferente: " << mac_to_string(remote).substr(0, 14) << "\n";
    std::cout << "Esperado: RAW (VM remota)\n";

    int result4 = NicType::send(my_mac, remote, Ethernet::PROTOCOL_TEST, msg, sizeof(msg));
    std::cout << "Resultado: " << result4 << " bytes\n";

    // ==========================================
    // CENÁRIO 5: BROADCAST GLOBAL
    // ==========================================
    std::cout << "\n=== CENÁRIO 5: BROADCAST GLOBAL ===\n";
    auto global_broadcast = Ethernet::Address::broadcast();
    std::cout << "Destino: " << mac_to_string(global_broadcast) << " (todos processos do mundo)\n";
    std::cout << "VM ID: FF:FF:FF:FF:FF (global)\n";
    std::cout << "Esperado: RAW (broadcast global)\n";

    int result5 = NicType::send(my_mac, global_broadcast, Ethernet::PROTOCOL_TEST, msg, sizeof(msg));
    std::cout << "Resultado: " << result5 << " bytes\n";

    std::cout << "\n========================================\n";
    std::cout << "     TESTE NIC SINGLETON CONCLUÍDO\n";
    std::cout << " 1 Carro = 1 NIC Singleton = Múltiplos Processos\n";
    std::cout << " API: NIC::send(src, dst, prot, data, size)\n";
    std::cout << "========================================\n";

    NicType::close();
    return 0;
}