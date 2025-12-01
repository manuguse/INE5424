#include <iostream>
#include <iomanip>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <chrono>
#include <thread>
#include <cstring>
#include <atomic>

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
// Intra-VM: 1 Gateway + N Components no MESMO VM
// ============================================================================
//
// Processo Gateway (1 por VM):
//   - Protocol + NIC + RawSocketEngine + SharedMemoryEngine
//   - ComponentIPCChannel (initialize())
//
// Processos Component (N por VM):
//   - Component + Communicator
//   - ComponentIPCChannel (attach())
//   - IPC com Gateway via IPCChannel (SEM NIC/engines)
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
void gateway_process()
{
    std::cout << "\n[GATEWAY] Starting Gateway Process (PID=" << getpid() << ")" << std::endl;

    // 1. Criar arquivo para ftok
    system("touch /tmp/automotive_ipc");

    // 2. Inicializar ComponentIPCChannel
    std::cout << "[GATEWAY] Initializing ComponentIPCChannel..." << std::endl;
    ComponentIPCChannel::initialize();

    // 3. Criar Engines
    std::cout << "[GATEWAY] Creating engines..." << std::endl;
    Ethernet::Address vm_mac;
    vm_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, 0xA0};  // Intra-VM MAC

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

    // 6. Loop de encaminhamento IPC ↔ Network
    std::cout << "[GATEWAY] Entering main loop (forwarding IPC ↔ Network)..." << std::endl;

    std::atomic<bool> running{true};

    // Thread 1: IPC → Network
    std::thread ipc_to_network([&running, &protocol, &vm_mac]() {
        std::cout << "[GATEWAY] IPC→Network thread started" << std::endl;

        while (running) {
            uint16_t src_port, dst_port;
            uint8_t buffer[ComponentIPCChannel::MTU];

            int size = ComponentIPCChannel::read(&src_port, &dst_port, buffer, ComponentIPCChannel::MTU);

            if (size > 0 && running) {
                std::cout << "[GATEWAY] IPC→Network: " << size << " bytes from port "
                          << src_port << " to " << dst_port << std::endl;

                GatewayProtocol::Address from(vm_mac, src_port);

                GatewayProtocol::Address to;
                if (dst_port == 0xFF) {
                    // Broadcast
                    GatewayProtocol::NIC_Address broadcast_mac{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
                    to = GatewayProtocol::Address(broadcast_mac, 0xFF);
                } else {
                    to = GatewayProtocol::Address(vm_mac, dst_port);
                }

                protocol.send_impl(from, to, buffer, size);
            }
        }

        std::cout << "[GATEWAY] IPC→Network thread stopped" << std::endl;
    });

    // Thread 2: Network → IPC
    std::thread network_to_ipc([&running, &protocol]() {
        std::cout << "[GATEWAY] Network→IPC thread started" << std::endl;

        while (running) {
            uint8_t buffer[GatewayProtocol::MTU + 100];
            GatewayProtocol::Address from;

            // Receive from network via Protocol on port 0 (Gateway port for RESPONSE messages)
            int size = protocol.receive_impl(&from, buffer, sizeof(buffer), 0);

            if (size > 0 && running) {
                std::cout << "[GATEWAY] Network→IPC: " << size << " bytes from port "
                          << from.port << std::endl;

                // Write to ComponentIPCChannel for Components to read via IPCChannel
                ComponentIPCChannel::write(
                    static_cast<uint16_t>(from.port),  // src_port
                    0xFF,  // dst_port (broadcast to all components)
                    buffer,
                    static_cast<uint16_t>(size)
                );
            }
        }

        std::cout << "[GATEWAY] Network→IPC thread stopped" << std::endl;
    });

    // Esperar 20 segundos para teste completar
    std::this_thread::sleep_for(std::chrono::seconds(20));

    std::cout << "[GATEWAY] Shutting down..." << std::endl;
    running = false;

    // Wake up threads by sending dummy message
    protocol.send_impl(
        GatewayProtocol::Address(vm_mac, 0xFF),
        GatewayProtocol::Address(vm_mac, 0xFF),
        nullptr, 0
    );

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    if (ipc_to_network.joinable()) {
        ipc_to_network.join();
    }
    if (network_to_ipc.joinable()) {
        network_to_ipc.join();
    }

    nic.close_impl();
    ComponentIPCChannel::cleanup();
}

// ============================================================================
// PROCESSO COMPONENT (Temperature Sensor 1)
// ============================================================================
void component_temperature_sensor_1(uint32_t origin)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    std::cout << "\n[COMPONENT] Temperature Sensor 1 starting (PID=" << getpid() << ", origin=" << origin << ")" << std::endl;

    ComponentIPCChannel::attach();

    IPCChannel::NIC_Address dummy_mac;
    dummy_mac.bytes = {{0, 0, 0, 0, 0, 0}};

    IPCChannel::Address comp_addr(dummy_mac, 1);
    ComponentCommunicator comm(&IPCChannel::instance(), comp_addr);
    ComponentType sensor(&comm, comp_addr, origin);

    std::cout << "[COMPONENT] ✅ Component ready (origin=" << origin << ")" << std::endl;

    sensor.can_produce(DataType::TEMPERATURE, [](uint8_t* value_out, uint16_t& size_out) {
        float temp = 25.5f + (rand() % 10) / 10.0f;
        std::memcpy(value_out, &temp, sizeof(float));
        size_out = sizeof(float);
    });

    std::cout << "[COMPONENT] Registered TEMPERATURE producer" << std::endl;
    std::cout << "[COMPONENT] Waiting for interests (15s)..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(15));

    std::cout << "[COMPONENT] Temperature sensor 1 shutting down" << std::endl;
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

    IPCChannel::Address comp_addr(dummy_mac, 2);
    ComponentCommunicator comm(&IPCChannel::instance(), comp_addr);
    ComponentType sensor(&comm, comp_addr, origin);

    std::cout << "[COMPONENT] ✅ Component ready (origin=" << origin << ")" << std::endl;

    sensor.can_produce(DataType::SPEED, [](uint8_t* value_out, uint16_t& size_out) {
        float speed = 60.0f + (rand() % 40);
        std::memcpy(value_out, &speed, sizeof(float));
        size_out = sizeof(float);
    });

    std::cout << "[COMPONENT] Registered SPEED producer" << std::endl;
    std::cout << "[COMPONENT] Waiting for interests (15s)..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(15));

    std::cout << "[COMPONENT] Speed sensor shutting down" << std::endl;
}

// ============================================================================
// PROCESSO COMPONENT (Temperature Sensor 2)
// ============================================================================
void component_temperature_sensor_2(uint32_t origin)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    std::cout << "\n[COMPONENT] Temperature Sensor 2 starting (PID=" << getpid() << ", origin=" << origin << ")" << std::endl;

    ComponentIPCChannel::attach();

    IPCChannel::NIC_Address dummy_mac;
    dummy_mac.bytes = {{0, 0, 0, 0, 0, 0}};

    IPCChannel::Address comp_addr(dummy_mac, 3);
    ComponentCommunicator comm(&IPCChannel::instance(), comp_addr);
    ComponentType sensor(&comm, comp_addr, origin);

    std::cout << "[COMPONENT] ✅ Component ready (origin=" << origin << ")" << std::endl;

    sensor.can_produce(DataType::TEMPERATURE, [](uint8_t* value_out, uint16_t& size_out) {
        float temp = 24.0f + (rand() % 20) / 10.0f;
        std::memcpy(value_out, &temp, sizeof(float));
        size_out = sizeof(float);
    });

    std::cout << "[COMPONENT] Registered TEMPERATURE producer" << std::endl;
    std::cout << "[COMPONENT] Waiting for interests (15s)..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(15));

    std::cout << "[COMPONENT] Temperature sensor 2 shutting down" << std::endl;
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

    IPCChannel::Address comp_addr(dummy_mac, 4);
    ComponentCommunicator comm(&IPCChannel::instance(), comp_addr);
    ComponentType display(&comm, comp_addr, origin);

    std::cout << "[COMPONENT] ✅ Component ready (origin=" << origin << ")" << std::endl;

    // Dar tempo para sensores registrarem
    std::cout << "[COMPONENT] Waiting for sensors to register..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(2));

    // Declarar interesses
    uint64_t now = get_timestamp_us();
    uint64_t TI = now + 500000;      // Start in 500ms
    uint64_t TF = now + 12000000;    // End in 12s

    std::cout << "\n📢 [COMPONENT] Declaring interest in TEMPERATURE (period=600ms)" << std::endl;
    display.declare_interest(DataType::TEMPERATURE, 600000, TI, TF);

    std::cout << "📢 [COMPONENT] Declaring interest in SPEED (period=400ms)" << std::endl;
    display.declare_interest(DataType::SPEED, 400000, TI, TF);

    // Receber responses
    std::cout << "\n[COMPONENT] Receiving responses for 13s..." << std::endl;
    auto start_time = std::chrono::steady_clock::now();
    int temp_count = 0, speed_count = 0;

    while (std::chrono::steady_clock::now() - start_time < std::chrono::seconds(13)) {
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
// MAIN - Gateway + 4 Components
// ============================================================================
int main()
{
    std::cout << "========================================" << std::endl;
    std::cout << "   QEMU INTRA-VM PUB/SUB TEST" << std::endl;
    std::cout << "   GATEWAY ARCHITECTURE" << std::endl;
    std::cout << "========================================" << std::endl;

    srand(time(nullptr));

    // 1. Primeiro: inicializar IPC no processo principal
    std::cout << "[MAIN] Initializing IPC..." << std::endl;
    system("touch /tmp/automotive_ipc");
    ComponentIPCChannel::initialize();
    std::cout << "[MAIN] IPC initialized" << std::endl;

    // 2. Dar tempo para IPC estar pronto
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    pid_t child_pids[5];  // 4 Components + 1 Gateway

    // 3. Fork 4 Component processes (agora IPC já está pronto)
    for (int i = 0; i < 4; ++i) {
        pid_t pid = fork();

        if (pid == 0) {
            // Child process: Component
            switch (i) {
                case 0:
                    component_temperature_sensor_1(1001);
                    break;
                case 1:
                    component_speed_sensor(1002);
                    break;
                case 2:
                    component_temperature_sensor_2(1003);
                    break;
                case 3:
                    component_dashboard(2001);
                    break;
            }
            exit(0);
        } else if (pid > 0) {
            child_pids[i] = pid;
            std::cout << "[MAIN] Started component process " << (i + 1) << " with PID " << pid << std::endl;
        } else {
            perror("fork failed");
            for (int j = 0; j < i; ++j) {
                kill(child_pids[j], SIGTERM);
            }
            ComponentIPCChannel::cleanup();
            return 1;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    // 4. Fork Gateway process separado (ao invés de main ser Gateway)
    std::cout << "\n[MAIN] All 4 component processes started" << std::endl;
    std::cout << "[MAIN] Starting Gateway process..." << std::endl;

    pid_t gateway_pid = fork();

    if (gateway_pid == 0) {
        // Child: Gateway
        // Criar arquivo ftok (redundante mas seguro)
        system("touch /tmp/automotive_ipc");

        // Criar Engines
        Ethernet::Address vm_mac;
        vm_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, 0xA0};

        RawSocketEngine raw_engine(vm_mac);
        SharedMemoryEngine shared_engine(vm_mac);

        // Criar NIC
        GatewayNIC nic(raw_engine, shared_engine);
        if (!nic.open_impl()) {
            std::cerr << "[GATEWAY] ❌ Failed to open NIC" << std::endl;
            exit(1);
        }

        // Criar Protocol
        GatewayProtocol protocol(&nic);
        std::cout << "[GATEWAY] ✅ Gateway ready (PID=" << getpid() << ")" << std::endl;

        // Loop de encaminhamento BIDIRECIONAL: IPC ↔ Network
        std::cout << "[GATEWAY] Entering main loop (forwarding IPC ↔ Network)..." << std::endl;

        std::atomic<bool> running{true};

        // Thread 1: IPC → Network
        std::thread ipc_to_network([&running, &protocol, &vm_mac]() {
            std::cout << "[GATEWAY] IPC→Network thread started" << std::endl;
            while (running) {
                uint16_t src_port, dst_port;
                uint8_t buffer[ComponentIPCChannel::MTU];

                int size = ComponentIPCChannel::read(&src_port, &dst_port, buffer, ComponentIPCChannel::MTU);

                if (size > 0 && running) {
                    std::cout << "[GATEWAY] IPC→Network: " << size << " bytes from port "
                             << src_port << " to " << dst_port << std::endl;

                    GatewayProtocol::Address from(vm_mac, src_port);

                    GatewayProtocol::Address to;
                    if (dst_port == 0xFF) {
                        GatewayProtocol::NIC_Address broadcast_mac{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
                        to = GatewayProtocol::Address(broadcast_mac, 0xFF);
                    } else {
                        to = GatewayProtocol::Address(vm_mac, dst_port);
                    }

                    protocol.send_impl(from, to, buffer, size);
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

                // Receber de TODAS as portas (broadcast 0xFF para aceitar tudo)
                int size = protocol.receive_impl(&from, buffer, sizeof(buffer), 0xFF);

                if (size > 0 && running) {
                    std::cout << "[GATEWAY] Network→IPC: " << size << " bytes from port "
                             << from.port << std::endl;

                    // Escrever em ComponentIPCChannel (IPC shared memory)
                    // Components em outros processos lerão via IPCChannel reader thread
                    int written = ComponentIPCChannel::write(
                        static_cast<uint16_t>(from.port),
                        0xFF,  // Broadcast para todos componentes
                        buffer,
                        static_cast<uint16_t>(size)
                    );

                    std::cout << "[GATEWAY] Network→IPC: Wrote " << written << " bytes to IPC" << std::endl;
                }
            }
            std::cout << "[GATEWAY] Network→IPC thread stopped" << std::endl;
        });

        // Esperar 20 segundos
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
        exit(0);
    } else if (gateway_pid > 0) {
        child_pids[4] = gateway_pid;
        std::cout << "[MAIN] Gateway process started with PID " << gateway_pid << std::endl;
    } else {
        perror("fork gateway failed");
        for (int j = 0; j < 4; ++j) {
            kill(child_pids[j], SIGTERM);
        }
        ComponentIPCChannel::cleanup();
        return 1;
    }

    // 5. Wait for all processes
    std::cout << "\n[MAIN] Waiting for components and gateway to finish..." << std::endl;
    for (int i = 0; i < 5; ++i) {
        int status;
        waitpid(child_pids[i], &status, 0);
        if (i < 4) {
            std::cout << "[MAIN] Component process " << (i + 1) << " (PID " << child_pids[i] << ") completed" << std::endl;
        } else {
            std::cout << "[MAIN] Gateway process (PID " << child_pids[i] << ") completed" << std::endl;
        }
    }

    // 6. Cleanup IPC
    ComponentIPCChannel::cleanup();

    std::cout << "\n========================================" << std::endl;
    std::cout << "          TEST COMPLETED" << std::endl;
    std::cout << "========================================" << std::endl;

    return 0;
}
