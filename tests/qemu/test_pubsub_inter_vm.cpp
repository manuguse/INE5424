#include <iostream>
#include <iomanip>
#include <unistd.h>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <sys/wait.h>
#include <signal.h>

#include "../../includes/component.h"
#include "../../includes/communicator.h"
#include "../../includes/protocol.h"
#include "../../includes/nic.h"
#include "../../includes/raw_socket_engine.h"
#include "../../includes/shared_memory_engine.h"
#include "../../includes/component_ipc_channel.h"
#include "../../includes/ipc_channel.h"

// ============================================================================
// ARQUITETURA GATEWAY (conforme instrucoes_completas.md)
// ============================================================================
//
// Processo Gateway (1 por VM):
//   - Protocol + NIC + RawSocketEngine + SharedMemoryEngine
//   - ComponentIPCChannel (initialize())
//
// Processo Component (1 por VM neste teste):
//   - Component + Communicator
//   - ComponentIPCChannel (attach())
//   - IPC com Gateway via write()/read()
//   - USA IPCChannel (NÃO cria NIC/engines)
//
// ============================================================================

// Gateway types (usa Protocol com NIC e engines)
using GatewayNIC = NIC<RawSocketEngine, SharedMemoryEngine>;
using GatewayProtocol = Protocol<GatewayNIC>;

// Component types (usa IPCChannel sem NIC/engines)
using ComponentCommunicator = Communicator<IPCChannel>;
using ComponentType = Component<ComponentCommunicator>;

uint64_t get_timestamp_us()
{
    auto now = std::chrono::system_clock::now();
    auto duration = now.time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
}

// ============================================================================
// PROCESSO GATEWAY
// ============================================================================
void gateway_process(const Ethernet::Address& vm_mac)
{
    std::cout << "\n[GATEWAY] Starting Gateway Process (PID=" << getpid() << ")" << std::endl;
    std::cout << "[GATEWAY] MAC: " << std::hex;
    for (int i = 0; i < 6; i++) {
        std::cout << (i > 0 ? ":" : "") << std::setw(2) << std::setfill('0')
                  << (int)vm_mac.bytes[i];
    }
    std::cout << std::dec << std::endl;

    // 1. Criar arquivo para ftok (ComponentIPCChannel precisa)
    system("touch /tmp/automotive_ipc");

    // 2. Inicializar ComponentIPCChannel (cria shared memory + semaphores)
    std::cout << "[GATEWAY] Initializing ComponentIPCChannel..." << std::endl;
    ComponentIPCChannel::initialize();

    // 3. Criar Engines
    std::cout << "[GATEWAY] Creating engines..." << std::endl;
    RawSocketEngine raw_engine(vm_mac);
    SharedMemoryEngine shared_engine(vm_mac);

    // 4. Criar NIC
    GatewayNIC nic(raw_engine, shared_engine);
    std::cout << "[GATEWAY] Opening NIC..." << std::endl;
    if (!nic.open_impl()) {
        std::cerr << "[GATEWAY] ❌ Failed to open NIC" << std::endl;
        ComponentIPCChannel::cleanup();
        return;
    }

    // 5. Criar Protocol
    GatewayProtocol protocol(&nic);
    std::cout << "[GATEWAY] ✅ Gateway ready" << std::endl;

    // 6. Loop principal: encaminhar mensagens entre IPC e Network
    std::cout << "[GATEWAY] Entering main loop (forwarding IPC ↔ Network)..." << std::endl;

    std::atomic<bool> running{true};

    // Thread 1: IPC → Network (lê de ComponentIPCChannel, envia via Protocol)
    std::thread ipc_to_network([&running, &protocol, &vm_mac]() {
        std::cout << "[GATEWAY] IPC→Network thread started" << std::endl;

        while (running) {
            uint16_t src_port, dst_port;
            uint8_t buffer[ComponentIPCChannel::MTU];

            // Read from IPC (non-blocking with timeout would be better, but read() blocks)
            // We'll use a simple approach: read with timeout via select-like mechanism
            // For now, just read (this will block until component sends)
            int size = ComponentIPCChannel::read(&src_port, &dst_port, buffer, ComponentIPCChannel::MTU);

            if (size > 0 && running) {
                std::cout << "[GATEWAY] IPC→Network: Received " << size << " bytes from port "
                         << src_port << " to port " << dst_port << std::endl;

                // Forward to network via Protocol
                GatewayProtocol::Address from(vm_mac, src_port);

                GatewayProtocol::Address to;
                if (dst_port == 0xFF) {
                    // Broadcast
                    GatewayProtocol::NIC_Address broadcast_mac{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
                    to = GatewayProtocol::Address(broadcast_mac, 0xFF);
                } else {
                    // Unicast (use VM MAC with specified port)
                    to = GatewayProtocol::Address(vm_mac, dst_port);
                }

                int sent = protocol.send_impl(from, to, buffer, size);
                std::cout << "[GATEWAY] IPC→Network: Sent " << sent << " bytes to network" << std::endl;
            }
        }

        std::cout << "[GATEWAY] IPC→Network thread stopped" << std::endl;
    });

    // Thread 2: Network → IPC (escreve em ComponentIPCChannel para Components)
    std::thread network_to_ipc([&running, &protocol]() {
        std::cout << "[GATEWAY] Network→IPC thread started" << std::endl;

        while (running) {
            uint8_t buffer[GatewayProtocol::MTU + 100];
            GatewayProtocol::Address from;

            // Receive from network via Protocol (broadcast port)
            int size = protocol.receive_impl(&from, buffer, sizeof(buffer), 0xFF);

            if (size > 0 && running) {
                std::cout << "[GATEWAY] Network→IPC: Received " << size << " bytes from port "
                         << from.port << std::endl;

                // Escrever em ComponentIPCChannel (IPC shared memory)
                // Components em outros processos lerão via IPCChannel reader thread
                int written = ComponentIPCChannel::write(
                    static_cast<uint16_t>(from.port),
                    0xFF,  // Broadcast to all components
                    buffer,
                    static_cast<uint16_t>(size)
                );

                std::cout << "[GATEWAY] Network→IPC: Wrote " << written << " bytes to IPC" << std::endl;
            }
        }

        std::cout << "[GATEWAY] Network→IPC thread stopped" << std::endl;
    });

    // Esperar 20 segundos para teste completar
    std::this_thread::sleep_for(std::chrono::seconds(20));

    std::cout << "[GATEWAY] Shutting down..." << std::endl;

    // CRITICAL: Stop threads BEFORE any cleanup
    running = false;

    // Wake up any threads blocked in IPC read by posting dummy signals
    // This unblocks sem_wait in ComponentIPCChannel::read()
    protocol.send_impl(
        GatewayProtocol::Address(vm_mac, 0xFF),
        GatewayProtocol::Address(vm_mac, 0xFF),
        nullptr, 0);  // Dummy wake-up message

    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // Wait for threads to finish their current operations
    if (ipc_to_network.joinable()) {
        ipc_to_network.join();
    }
    if (network_to_ipc.joinable()) {
        network_to_ipc.join();
    }

    std::cout << "[GATEWAY] Threads stopped, closing NIC..." << std::endl;

    nic.close_impl();
    ComponentIPCChannel::cleanup();
}

// ============================================================================
// PROCESSO COMPONENT (Temperature Sensor)
// ============================================================================
void component_temperature_sensor(uint32_t origin)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(500)); // Esperar Gateway inicializar

    std::cout << "\n[COMPONENT] Temperature Sensor starting (PID=" << getpid() << ", origin=" << origin << ")" << std::endl;

    // 1. Attach ao ComponentIPCChannel do Gateway
    std::cout << "[COMPONENT] Attaching to ComponentIPCChannel..." << std::endl;
    ComponentIPCChannel::attach();

    // 2. Criar Communicator (usa IPCChannel - SEM NIC/engines)
    IPCChannel::NIC_Address dummy_mac; // MAC não importa para component
    dummy_mac.bytes = {{0, 0, 0, 0, 0, 0}};

    IPCChannel::Address comp_addr(dummy_mac, 1); // port=1
    ComponentCommunicator comm(&IPCChannel::instance(), comp_addr);

    // 3. Criar Component
    ComponentType sensor(&comm, comp_addr, origin);
    std::cout << "[COMPONENT] ✅ Component ready (origin=" << origin << ")" << std::endl;

    // 4. Registrar produtor de TEMPERATURE
    sensor.can_produce(DataType::TEMPERATURE, [](uint8_t* value_out, uint16_t& size_out) {
        float temp = 25.0f + (rand() % 30) / 10.0f;  // 25.0-27.9°C
        std::memcpy(value_out, &temp, sizeof(float));
        size_out = sizeof(float);
        std::cout << "🌡️  [SENSOR] Producing TEMP: " << temp << "°C" << std::endl;
    });

    std::cout << "[COMPONENT] Registered TEMPERATURE producer" << std::endl;

    // 5. Esperar por interests e responder
    std::cout << "[COMPONENT] Waiting for interests (15s)..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(15));

    std::cout << "[COMPONENT] Temperature sensor shutting down" << std::endl;
}

// ============================================================================
// PROCESSO COMPONENT (Speed Sensor)
// ============================================================================
void component_speed_sensor(uint32_t origin)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    std::cout << "\n[COMPONENT] Speed Sensor starting (PID=" << getpid() << ", origin=" << origin << ")" << std::endl;

    ComponentIPCChannel::attach();

    IPCChannel::NIC_Address dummy_mac;
    dummy_mac.bytes = {{0, 0, 0, 0, 0, 0}};

    IPCChannel::Address comp_addr(dummy_mac, 1);
    ComponentCommunicator comm(&IPCChannel::instance(), comp_addr);
    ComponentType sensor(&comm, comp_addr, origin);

    std::cout << "[COMPONENT] ✅ Component ready (origin=" << origin << ")" << std::endl;

    sensor.can_produce(DataType::SPEED, [](uint8_t* value_out, uint16_t& size_out) {
        float speed = 50.0f + (rand() % 100) / 10.0f;  // 50.0-59.9 km/h
        std::memcpy(value_out, &speed, sizeof(float));
        size_out = sizeof(float);
        std::cout << "🚗 [SENSOR] Producing SPEED: " << speed << " km/h" << std::endl;
    });

    std::cout << "[COMPONENT] Registered SPEED producer" << std::endl;
    std::cout << "[COMPONENT] Waiting for interests (15s)..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(15));

    std::cout << "[COMPONENT] Speed sensor shutting down" << std::endl;
}

// ============================================================================
// PROCESSO COMPONENT (Dashboard)
// ============================================================================
void component_dashboard(uint32_t origin)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    std::cout << "\n[COMPONENT] Dashboard starting (PID=" << getpid() << ", origin=" << origin << ")" << std::endl;

    ComponentIPCChannel::attach();

    IPCChannel::NIC_Address dummy_mac;
    dummy_mac.bytes = {{0, 0, 0, 0, 0, 0}};

    IPCChannel::Address comp_addr(dummy_mac, 1);
    ComponentCommunicator comm(&IPCChannel::instance(), comp_addr);
    ComponentType display(&comm, comp_addr, origin);

    std::cout << "[COMPONENT] ✅ Component ready (origin=" << origin << ")" << std::endl;

    // Dar tempo para sensores registrarem producers
    std::cout << "[COMPONENT] Waiting for sensors to register..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(2));

    // Declarar interesses
    uint64_t now = get_timestamp_us();
    uint64_t TI = now + 500000;      // Start in 500ms
    uint64_t TF = now + 10000000;    // End in 10s

    std::cout << "\n📢 [COMPONENT] Declaring interest in TEMPERATURE (period=100ms)" << std::endl;
    display.declare_interest(DataType::TEMPERATURE, 100000, TI, TF);

    std::cout << "📢 [COMPONENT] Declaring interest in SPEED (period=20ms)" << std::endl;
    display.declare_interest(DataType::SPEED, 20000, TI, TF);

    // Receber responses
    std::cout << "\n[COMPONENT] Receiving responses for 10s..." << std::endl;
    auto start_time = std::chrono::steady_clock::now();
    int temp_count = 0, speed_count = 0;

    while (std::chrono::steady_clock::now() - start_time < std::chrono::seconds(10)) {
        ResponseMessage response;

        if (display.receive_response(&response)) {
            uint16_t resp_type;
            uint32_t resp_origin;
            std::memcpy(&resp_type, &response.type, sizeof(uint16_t));
            std::memcpy(&resp_origin, &response.origin, sizeof(uint32_t));

            if (resp_type == DataType::TEMPERATURE) {
                float temp = 0.0f;
                std::memcpy(&temp, response.value, sizeof(float));
                temp_count++;
                std::cout << "📊 [" << temp_count << "] 🌡️  TEMP from origin=" << resp_origin
                          << ": " << temp << "°C" << std::endl;
            } else if (resp_type == DataType::SPEED) {
                float speed = 0.0f;
                std::memcpy(&speed, response.value, sizeof(float));
                speed_count++;
                std::cout << "📊 [" << speed_count << "] 🚗 SPEED from origin=" << resp_origin
                          << ": " << speed << " km/h" << std::endl;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "   DASHBOARD TEST COMPLETED" << std::endl;
    std::cout << "   Total TEMP responses: " << temp_count << std::endl;
    std::cout << "   Total SPEED responses: " << speed_count << std::endl;
    std::cout << "========================================" << std::endl;
}

// ============================================================================
// MAIN - Determina VM e inicia Gateway + Component
// ============================================================================
int main()
{
    const char* vm_id_env = std::getenv("VM_ID");
    int vm_id = vm_id_env ? std::atoi(vm_id_env) : 0;

    if (vm_id == 0) {
        std::cerr << "ERROR: VM_ID environment variable not set!" << std::endl;
        return 1;
    }

    srand(time(nullptr) + vm_id);
    std::cout << "========================================" << std::endl;
    std::cout << "   VM" << vm_id << " - GATEWAY ARCHITECTURE" << std::endl;
    std::cout << "========================================" << std::endl;

    // Configurar MAC baseado no VM_ID
    Ethernet::Address vm_mac;
    vm_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, static_cast<uint8_t>(0x10 + vm_id)};

    // Fork: Parent = Gateway, Child = Component
    pid_t component_pid = fork();

    if (component_pid == 0) {
        // Processo FILHO: Component
        switch (vm_id) {
            case 1:
                component_temperature_sensor(1001);
                break;
            case 2:
                component_speed_sensor(1002);
                break;
            case 3:
                component_dashboard(2001);
                break;
        }
        exit(0);
    } else if (component_pid > 0) {
        // Processo PAI: Gateway
        gateway_process(vm_mac);

        // Aguardar component terminar
        int status;
        waitpid(component_pid, &status, 0);
        std::cout << "\n[GATEWAY] Component process finished" << std::endl;
    } else {
        perror("fork failed");
        return 1;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "   VM" << vm_id << " TEST COMPLETED" << std::endl;
    std::cout << "========================================" << std::endl;

    return 0;
}
