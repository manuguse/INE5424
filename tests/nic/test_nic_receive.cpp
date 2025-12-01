#include <iostream>
#include <iomanip>
#include <sstream>
#include <string>
#include "../../includes/ethernet.h"
#include "../../includes/engines.h"
#include "../../includes/nic.h"
#include "../../includes/observer.h"

std::string mac_to_string(const Ethernet::Address& mac) {
    std::stringstream ss;
    ss << std::hex << std::uppercase << std::setfill('0');
    for (int i = 0; i < 6; ++i) {
        if (i > 0) ss << ":";
        ss << std::setw(2) << static_cast<int>(mac.bytes[i]);
    }
    return ss.str();
}

// Observer mock para um protocolo específico
template <typename NicType>
class ProtocolObserver : public NicType::Observer
{
public:
    using ObserverBase = typename NicType::Observer;
    using BufferType   = typename NicType::BufferT;

    BufferType* wait_for_buffer()
    {
        return ObserverBase::updated();  // bloqueia até NIC.notify(...)
    }
};

int main()
{
    using NicType    = NIC<MockRawEngine, MockSharedEngine>;
    using Protocol   = NicType::ProtocolType;
    using BufferType = NicType::BufferT;

    auto my_mac = NicType::address();

    std::cout << "========================================\n";
    std::cout << "     TESTE RECEIVE NIC SINGLETON\n";
    std::cout << "========================================\n";
    std::cout << "Carro MAC: " << mac_to_string(my_mac) << "\n";
    std::cout << "VM ID (primeiros 5 bytes): " << mac_to_string(my_mac).substr(0, 14) << "\n";
    std::cout << "Process ID (último byte): " << mac_to_string(my_mac).substr(15) << "\n";
    std::cout << "========================================\n";

    NicType::open();

    // Observers para diferentes protocolos
    ProtocolObserver<NicType> obs1, obs2, obs3, obs4;

    Protocol prot1 = static_cast<Protocol>(0x88B5);  // Loopback
    Protocol prot2 = static_cast<Protocol>(0x88B5);  // Mesma VM
    Protocol prot3 = static_cast<Protocol>(0x88B5);  // Broadcast Local
    Protocol prot4 = static_cast<Protocol>(0x88B5);  // Remoto

    NicType::attach(&obs1, prot1);
    NicType::attach(&obs2, prot2);
    NicType::attach(&obs3, prot3);
    NicType::attach(&obs4, prot4);

    char payload[128];
    Ethernet::Address src, dst;

    // ==========================================
    // CENÁRIO 1: LOOPBACK (para mim mesmo)
    // ==========================================
    std::cout << "\n=== CENÁRIO 1: LOOPBACK ===\n";
    std::cout << "Simulando frame: outro processo -> meu MAC exato\n";
    std::cout << "Destino: " << mac_to_string(my_mac) << "\n";
    std::cout << "Protocolo: 0x" << std::hex << prot1 << std::dec << "\n";

    // Simula frame vindo via SHARED (loopback sempre via shared)
    Ethernet::Address external_src({0x11, 0x22, 0x33, 0x44, 0x55, 0x01});

    // Acessa engines através do singleton
    auto& shared = NicType::shared_engine();
    auto& raw = NicType::raw_engine();

    shared.simulate_incoming_with_mac(external_src, my_mac, prot1, "LOOPBACK DATA");

    BufferType* buf1 = obs1.wait_for_buffer();
    int n1 = NicType::receive(buf1, &src, &dst, payload, sizeof(payload));
    std::string s1(payload, payload + n1);

    std::cout << "RESULTADO:\n";
    std::cout << "  - Engine: SHARED\n";
    std::cout << "  - Origem: " << mac_to_string(src) << "\n";
    std::cout << "  - Destino: " << mac_to_string(dst) << "\n";
    std::cout << "  - Payload: \"" << s1 << "\"\n";
    NicType::free(buf1);

    // ==========================================
    // CENÁRIO 2: MESMA VM (processo diferente)
    // ==========================================
    std::cout << "\n=== CENÁRIO 2: MESMA VM ===\n";
    Ethernet::Address same_vm_dst({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x88});  // mesma VM, esp diferente
    std::cout << "Simulando frame: processo diferente mesma VM\n";
    std::cout << "Destino: " << mac_to_string(same_vm_dst) << "\n";
    std::cout << "VM ID igual: " << mac_to_string(same_vm_dst).substr(0, 14) << "\n";
    std::cout << "Especialização diferente: " << mac_to_string(same_vm_dst).substr(15) << "\n";
    std::cout << "Protocolo: 0x" << std::hex << prot2 << std::dec << "\n";

    // Simula frame vindo via SHARED (mesma VM)
    Ethernet::Address same_vm_src({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x77});
    shared.simulate_incoming_with_mac(same_vm_src, same_vm_dst, prot2, "SAME VM DATA");

    BufferType* buf2 = obs2.wait_for_buffer();
    int n2 = NicType::receive(buf2, &src, &dst, payload, sizeof(payload));
    std::string s2(payload, payload + n2);

    std::cout << "RESULTADO:\n";
    std::cout << "  - Engine: SHARED\n";
    std::cout << "  - Origem: " << mac_to_string(src) << "\n";
    std::cout << "  - Destino: " << mac_to_string(dst) << "\n";
    std::cout << "  - Payload: \"" << s2 << "\"\n";
    NicType::free(buf2);

    // ==========================================
    // CENÁRIO 3: BROADCAST LOCAL VM
    // ==========================================
    std::cout << "\n=== CENÁRIO 3: BROADCAST LOCAL VM ===\n";
    Ethernet::Address vm_broadcast({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0xFF});  // broadcast na VM
    std::cout << "Simulando frame: broadcast para toda a VM\n";
    std::cout << "Destino: " << mac_to_string(vm_broadcast) << "\n";
    std::cout << "VM ID igual: " << mac_to_string(vm_broadcast).substr(0, 14) << "\n";
    std::cout << "Protocolo: 0x" << std::hex << prot3 << std::dec << "\n";

    // Simula frame vindo via SHARED (broadcast local)
    shared.simulate_incoming_with_mac(same_vm_src, vm_broadcast, prot3, "LOCAL BROADCAST");

    BufferType* buf3 = obs3.wait_for_buffer();
    int n3 = NicType::receive(buf3, &src, &dst, payload, sizeof(payload));
    std::string s3(payload, payload + n3);

    std::cout << "RESULTADO:\n";
    std::cout << "  - Engine: SHARED\n";
    std::cout << "  - Origem: " << mac_to_string(src) << "\n";
    std::cout << "  - Destino: " << mac_to_string(dst) << "\n";
    std::cout << "  - Payload: \"" << s3 << "\"\n";
    NicType::free(buf3);

    // ==========================================
    // CENÁRIO 4: REMOTO (VM diferente)
    // ==========================================
    std::cout << "\n=== CENÁRIO 4: REMOTO (VM DIFERENTE) ===\n";
    Ethernet::Address remote_dst({0x11, 0x22, 0x33, 0x44, 0x55, 0x99});  // VM diferente
    std::cout << "Simulando frame: VM diferente\n";
    std::cout << "Destino: " << mac_to_string(remote_dst) << "\n";
    std::cout << "VM ID diferente: " << mac_to_string(remote_dst).substr(0, 14) << "\n";
    std::cout << "Protocolo: 0x" << std::hex << prot4 << std::dec << "\n";

    // Simula frame vindo via RAW (VM diferente)
    Ethernet::Address remote_src({0x11, 0x22, 0x33, 0x44, 0x55, 0x66});
    raw.simulate_incoming_with_mac(remote_src, remote_dst, prot4, "REMOTE VM DATA");

    BufferType* buf4 = obs4.wait_for_buffer();
    int n4 = NicType::receive(buf4, &src, &dst, payload, sizeof(payload));
    std::string s4(payload, payload + n4);

    std::cout << "RESULTADO:\n";
    std::cout << "  - Engine: RAW\n";
    std::cout << "  - Origem: " << mac_to_string(src) << "\n";
    std::cout << "  - Destino: " << mac_to_string(dst) << "\n";
    std::cout << "  - Payload: \"" << s4 << "\"\n";
    NicType::free(buf4);

    std::cout << "\n========================================\n";
    std::cout << "    TESTE RECEIVE 4 CENÁRIOS CONCLUÍDO\n";
    std::cout << "========================================\n";

    NicType::close();
    return 0;
}