#include <iostream>
#include <iomanip>
#include <sstream>
#include <string>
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

// Função para aguardar dados em uma porta específica
template <typename MyProtocol>
int wait_and_receive_on_port(unsigned int port) {
    typename MyProtocol::Address from_addr;
    char buffer[512];

    std::cout << "  [Port " << port << "] Aguardando dados...\n";

    // Bloqueia aguardando dados na porta específica
    int received = MyProtocol::receive(&from_addr, buffer, sizeof(buffer), port);

    if (received > 0) {
        buffer[received] = '\0'; // null terminate para string
        std::cout << "  [Port " << port << "] Recebido " << received
                  << " bytes de " << mac_to_string(from_addr.paddr)
                  << ":specialization=" << from_addr.specialization()
          << ":port=" << from_addr.port << "\n";
        std::cout << "  [Port " << port << "] Dados: \"" << buffer << "\"\n";
    } else {
        std::cout << "  [Port " << port << "] Erro ou timeout\n";
    }

    return received;
}

int main()
{
    using NicType = NIC<MockRawEngine, MockSharedEngine>;
    using MyProtocol = Protocol<NicType>;

    auto my_mac = NicType::address();

    std::cout << "========================================\n";
    std::cout << "     TESTE RECEIVE PROTOCOL - 4 CENÁRIOS\n";
    std::cout << "========================================\n";
    std::cout << "MAC da NIC: " << mac_to_string(my_mac) << "\n";
    std::cout << "VM ID (primeiros 5 bytes): " << mac_to_string(my_mac).substr(0, 14) << "\n";
    std::cout << "Especialização (último byte): " << mac_to_string(my_mac).substr(15) << "\n";
    std::cout << "Protocol Number: 0x" << std::hex << MyProtocol::PROTOCOL_NUMBER << std::dec << "\n";
    std::cout << "========================================\n";

    NicType::open();

    // Anexa Protocol singleton à NIC
    MyProtocol::attach();

    // ==========================================
    // CENÁRIO 1: LOOPBACK (para mim mesmo)
    // ==========================================
    std::cout << "\n=== CENÁRIO 1: PROTOCOL LOOPBACK ===\n";
    std::cout << "Simulando protocolo: outro processo -> porta 100\n";
    std::cout << "Destino: " << mac_to_string(my_mac) << ":port=100\n";

    // Simula protocolo header + dados vindos via SHARED (loopback sempre via shared)
    MyProtocol::Header header1(200, 100, 13);  // src_port=200, dst_port=100, size=13
    header1.checksum = 200 + 100 + 13; // checksum simples

    std::string payload1 = "LOOPBACK DATA";
    std::vector<uint8_t> frame_payload1(sizeof(header1) + payload1.size());
    std::memcpy(frame_payload1.data(), &header1, sizeof(header1));
    std::memcpy(frame_payload1.data() + sizeof(header1), payload1.c_str(), payload1.size());

    Ethernet::Address external_src({0x11, 0x22, 0x33, 0x44, 0x55, 0x01}); // VM diferente, especialização 01
    auto& shared = NicType::shared_engine();
    auto& raw = NicType::raw_engine();

    shared.simulate_incoming_with_mac(external_src, my_mac, MyProtocol::PROTOCOL_NUMBER,
                                     frame_payload1.data(), frame_payload1.size());

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    wait_and_receive_on_port<MyProtocol>(100);

    // ==========================================
    // CENÁRIO 2: MESMA VM (processo diferente)
    // ==========================================
    std::cout << "\n=== CENÁRIO 2: PROTOCOL MESMA VM ===\n";
    Ethernet::Address same_vm_dst({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x88}); // mesma VM, especialização 88
    std::cout << "Simulando protocolo: processo diferente mesma VM\n";
    std::cout << "Destino: " << mac_to_string(same_vm_dst) << ":port=200\n";
    std::cout << "VM ID igual: " << mac_to_string(same_vm_dst).substr(0, 14) << "\n";

    MyProtocol::Header header2(150, 200, 13);  // src_port=150, dst_port=200, size=13
    header2.checksum = 150 + 200 + 13;

    std::string payload2 = "SAME VM DATA!";
    std::vector<uint8_t> frame_payload2(sizeof(header2) + payload2.size());
    std::memcpy(frame_payload2.data(), &header2, sizeof(header2));
    std::memcpy(frame_payload2.data() + sizeof(header2), payload2.c_str(), payload2.size());

    Ethernet::Address same_vm_src({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x77}); // mesma VM, especialização 77
    shared.simulate_incoming_with_mac(same_vm_src, same_vm_dst, MyProtocol::PROTOCOL_NUMBER,
                                     frame_payload2.data(), frame_payload2.size());

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    wait_and_receive_on_port<MyProtocol>(200);

    // ==========================================
    // CENÁRIO 3: BROADCAST LOCAL VM
    // ==========================================
    std::cout << "\n=== CENÁRIO 3: PROTOCOL BROADCAST LOCAL ===\n";
    Ethernet::Address vm_broadcast({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0xFF}); // broadcast na VM (FF = broadcast)
    std::cout << "Simulando protocolo: broadcast para toda a VM\n";
    std::cout << "Destino: " << mac_to_string(vm_broadcast) << ":port=300\n";

    MyProtocol::Header header3(250, 300, 15);  // src_port=250, dst_port=300, size=15
    header3.checksum = 250 + 300 + 15;

    std::string payload3 = "LOCAL BROADCAST";
    std::vector<uint8_t> frame_payload3(sizeof(header3) + payload3.size());
    std::memcpy(frame_payload3.data(), &header3, sizeof(header3));
    std::memcpy(frame_payload3.data() + sizeof(header3), payload3.c_str(), payload3.size());

    Ethernet::Address src_port250({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x77}); // mesma VM, especialização 77
    shared.simulate_incoming_with_mac(src_port250, vm_broadcast, MyProtocol::PROTOCOL_NUMBER,
                                     frame_payload3.data(), frame_payload3.size());

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    wait_and_receive_on_port<MyProtocol>(300);

    // ==========================================
    // CENÁRIO 4: REMOTO (VM diferente)
    // ==========================================
    std::cout << "\n=== CENÁRIO 4: PROTOCOL REMOTO ===\n";
    std::cout << "Simulando protocolo: VM diferente enviando para mim\n";
    std::cout << "Destino: " << mac_to_string(my_mac) << ":port=400\n";

    MyProtocol::Header header4(350, 400, 15);  // src_port=350, dst_port=400, size=15
    header4.checksum = 350 + 400 + 15;

    std::string payload4 = "REMOTE VM DATA!";
    std::vector<uint8_t> frame_payload4(sizeof(header4) + payload4.size());
    std::memcpy(frame_payload4.data(), &header4, sizeof(header4));
    std::memcpy(frame_payload4.data() + sizeof(header4), payload4.c_str(), payload4.size());

    Ethernet::Address remote_src({0x11, 0x22, 0x33, 0x44, 0x55, 0x66}); // VM diferente, especialização 66
    raw.simulate_incoming_with_mac(remote_src, my_mac, MyProtocol::PROTOCOL_NUMBER,
                                  frame_payload4.data(), frame_payload4.size());

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    wait_and_receive_on_port<MyProtocol>(400);

    MyProtocol::detach();

    std::cout << "\n========================================\n";
    std::cout << "    TESTE PROTOCOL RECEIVE CONCLUÍDO\n";
    std::cout << " API: Protocol::receive(from, data, size)\n";
    std::cout << " Singleton pattern + Port addressing\n";
    std::cout << " Decapsulação automática do header\n";
    std::cout << "========================================\n";

    NicType::close();
    return 0;
}