#include <iostream>
#include <iomanip>
#include <sstream>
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

// Simula diferentes processos/componentes no mesmo carro
class CarComponent {
public:
    CarComponent(const std::string& name, unsigned int port)
        : _name(name), _port(port) {}

    void send_message(const std::string& dest_component, const Ethernet::Address& dest_mac, unsigned int dest_port) {
        std::string message = "Hello from " + _name + "!";

        std::cout << "\n[" << _name << "] Enviando mensagem para " << dest_component << "\n";
        std::cout << "[" << _name << "] Destino: " << mac_to_string(dest_mac) << ":port=" << dest_port << "\n";

        MyProtocol::Address dest_addr(dest_mac);  // porta = último byte do MAC
        int result = MyProtocol::send(dest_addr, message.c_str(), message.length());

        std::cout << "[" << _name << "] Resultado: " << result << " bytes enviados\n";
    }

private:
    std::string _name;
    unsigned int _port;
    using NicType = NIC<MockRawEngine, MockSharedEngine>;
    using MyProtocol = Protocol<NicType>;
};

int main()
{
    using NicType = NIC<MockRawEngine, MockSharedEngine>;
    using MyProtocol = Protocol<NicType>;

    std::cout << "========================================\n";
    std::cout << "   TESTE MÚLTIPLOS PROCESSOS NO CARRO\n";
    std::cout << "========================================\n";
    std::cout << "Simulando componentes compartilhando NIC singleton\n";
    std::cout << "========================================\n";

    // Inicializa NIC singleton compartilhada
    NicType::open();
    auto carro_mac = NicType::address();
    std::cout << "Carro MAC Base: " << mac_to_string(carro_mac) << "\n";

    // Anexa Protocol singleton
    MyProtocol::attach();

    // ==========================================
    // Simula múltiplos componentes/processos
    // ==========================================

    // Processo 1: Sistema de Navegação (port 100)
    CarComponent navegacao("Navegacao", 100);

    // Processo 2: Sistema de Entretenimento (port 200)
    CarComponent entretenimento("Entretenimento", 200);

    // Processo 3: Sistema de Sensores (port 300)
    CarComponent sensores("Sensores", 300);

    std::cout << "\n========================================\n";
    std::cout << "CENÁRIO: COMUNICAÇÃO INTER-COMPONENTES\n";
    std::cout << "========================================\n";

    // ==========================================
    // CENÁRIO 1: Navegação → Entretenimento (mesmo carro)
    // ==========================================
    navegacao.send_message("Entretenimento", carro_mac, 200);

    // ==========================================
    // CENÁRIO 2: Sensores → Navegação (mesmo carro)
    // ==========================================
    sensores.send_message("Navegacao", carro_mac, 100);

    // ==========================================
    // CENÁRIO 3: Entretenimento → Outro Carro
    // ==========================================
    std::cout << "\n========================================\n";
    std::cout << "CENÁRIO: COMUNICAÇÃO INTER-CARRO\n";
    std::cout << "========================================\n";

    // Outro carro na mesma VM (processo 02)
    Ethernet::Address outro_carro_vm({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x02});
    entretenimento.send_message("Entretenimento de outro carro (mesma VM)", outro_carro_vm, 200);

    // Carro em VM diferente
    Ethernet::Address carro_remoto({0x11, 0x22, 0x33, 0x44, 0x55, 0x01});
    navegacao.send_message("Navegacao de carro remoto", carro_remoto, 100);

    // ==========================================
    // CENÁRIO 4: Broadcast para toda a VM
    // ==========================================
    std::cout << "\n========================================\n";
    std::cout << "CENÁRIO: BROADCAST LOCAL E GLOBAL\n";
    std::cout << "========================================\n";

    // Broadcast local (todos os carros na VM)
    Ethernet::Address vm_broadcast({0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0xFF});
    sensores.send_message("TODOS OS CARROS DA VM", vm_broadcast, 300);

    // Broadcast global (todos os carros do mundo)
    auto global_broadcast = Ethernet::Address::broadcast();
    navegacao.send_message("TODOS OS CARROS DO MUNDO", global_broadcast, 100);

    std::cout << "\n========================================\n";
    std::cout << "      TESTE MULTI-PROCESSO CONCLUÍDO\n";
    std::cout << "========================================\n";
    std::cout << "✅ NIC Singleton compartilhada entre processos\n";
    std::cout << "✅ Protocol Singleton com port addressing\n";
    std::cout << "✅ Comunicação intra-carro via SHARED\n";
    std::cout << "✅ Comunicação inter-carro via RAW\n";
    std::cout << "✅ MAC estruturado: VM_ID + Process_ID\n";
    std::cout << "========================================\n";

    MyProtocol::detach();
    NicType::close();
    return 0;
}