#include <iostream>
#include <iomanip>
#include <unistd.h>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <map>
#include <vector>
#include <cmath>

#include "../../includes/component.h"
#include "../../includes/communicator.h"
#include "../../includes/protocol.h"
#include "../../includes/nic.h"
#include "../../includes/engines.h"
#include "../../includes/raw_socket_engine.h"
#include "../../includes/shared_memory_engine.h"

// Inter-VM with PTP: RawSocketEngine for inter-VM communication
// VM0: RSU (Road Sign Unit) - PTP Master
// VM1-3: Vehicles - PTP Slaves

using InterVMNIC = NIC<RawSocketEngine, SharedMemoryEngine>;
using InterVMProtocol = Protocol<InterVMNIC>;
using InterVMCommunicator = Communicator<InterVMProtocol>;
using InterVMComponent = Component<InterVMCommunicator>;

// Helper para obter timestamp local (para debug/comparação)
uint64_t get_local_timestamp_us()
{
    auto now = std::chrono::system_clock::now();
    auto duration = now.time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
}

// Barreira simples: aguarda sincronização inicial
void sync_barrier(int num_peers)
{
    std::cout << "🔄 Sync barrier: waiting " << num_peers << " peers to start..." << std::endl;
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));  // 1s for all VMs to start
    std::cout << "✅ Sync barrier passed" << std::endl;
}

// VM0: RSU (Road Sign Unit) - PTP Master
void rsu_vm()
{
    std::cout << "========================================" << std::endl;
    std::cout << "   VM0: RSU (Road Sign Unit - PTP Master)" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "PID: " << getpid() << std::endl;

    // MAC único para RSU (VM0)
    Ethernet::Address rsu_mac;
    rsu_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, 0x10};

    std::cout << "NIC MAC: " << std::hex;
    for (int i = 0; i < 6; i++) {
        std::cout << (i > 0 ? ":" : "") << std::setw(2) << std::setfill('0')
                  << (int)rsu_mac.bytes[i];
    }
    std::cout << std::dec << std::endl;

    // Criar engines
    RawSocketEngine raw_engine(rsu_mac);
    SharedMemoryEngine shared_engine(rsu_mac);
    InterVMNIC nic(raw_engine, shared_engine);

    std::cout << "Opening NIC..." << std::endl;
    if (!nic.open_impl()) {
        std::cerr << "❌ ERROR: Failed to open NIC" << std::endl;
        return;
    }

    // Criar stack de comunicação (origin=0 for RSU)
    InterVMProtocol protocol(&nic, 0);
    InterVMProtocol::Address rsu_addr(rsu_mac, 1);
    InterVMCommunicator comm(&protocol, rsu_addr);
    InterVMComponent rsu(&comm, rsu_addr, 0);  // origin=0 for RSU

    std::cout << "✅ RSU Component ready (origin: 0)" << std::endl;

    // Inicializar como PTP Master
    std::cout << "🕐 Initializing PTP Master (sync period = 1s, kernel adjustment enabled)..." << std::endl;
    protocol.init_ptp_master(1000000, true);  // Sync every 1 second, adjust kernel clock

    sync_barrier(3);  // Wait for 3 vehicles to start

    std::cout << "✅ PTP Master running - broadcasting SYNC messages" << std::endl;
    std::cout << "🔄 RSU will run for 10 seconds..." << std::endl;

    // Keep RSU active for 10 seconds
    for (int i = 1; i <= 10; i++) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        uint64_t local_time = get_local_timestamp_us();
        uint64_t sync_time = protocol.get_sync_timestamp_us();

        std::cout << "⏰ [" << i << "s] RSU time: local=" << local_time
                  << " sync=" << sync_time
                  << " (offset=" << protocol.get_clock_offset() << "us)"
                  << std::endl;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "   VM0 RSU STOPPING" << std::endl;
    std::cout << "========================================" << std::endl;

    protocol.stop_ptp();
    nic.close_impl();
}

// VM1: Temperature Sensor (Producer + PTP Slave)
void temperature_sensor_vm()
{
    std::cout << "========================================" << std::endl;
    std::cout << "   VM1: TEMPERATURE SENSOR (PTP Slave)" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "PID: " << getpid() << std::endl;

    Ethernet::Address vm1_mac;
    vm1_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, 0x11};

    std::cout << "NIC MAC: " << std::hex;
    for (int i = 0; i < 6; i++) {
        std::cout << (i > 0 ? ":" : "") << std::setw(2) << std::setfill('0')
                  << (int)vm1_mac.bytes[i];
    }
    std::cout << std::dec << std::endl;

    RawSocketEngine raw_engine(vm1_mac);
    SharedMemoryEngine shared_engine(vm1_mac);
    InterVMNIC nic(raw_engine, shared_engine);

    if (!nic.open_impl()) {
        std::cerr << "❌ ERROR: Failed to open NIC" << std::endl;
        return;
    }

    InterVMProtocol protocol(&nic, 1001);
    InterVMProtocol::Address sensor_addr(vm1_mac, 1);
    InterVMCommunicator comm(&protocol, sensor_addr);
    InterVMComponent sensor(&comm, sensor_addr, 1001);

    std::cout << "✅ Component ready (origin: 1001)" << std::endl;

    // Inicializar como PTP Slave
    std::cout << "🕐 Initializing PTP Slave (max drift = 100ms, kernel adjustment enabled)..." << std::endl;
    protocol.init_ptp_slave(100000, true);  // Request sync if drift > 100ms, adjust kernel clock

    sync_barrier(3);

    // Registrar produtor de TEMPERATURE
    sensor.can_produce(DataType::TEMPERATURE, [](uint8_t* value_out, uint16_t& size_out) {
        float temp = 25.0f + (rand() % 30) / 10.0f;
        std::memcpy(value_out, &temp, sizeof(float));
        size_out = sizeof(float);
        std::cout << "🌡️  VM1 producing TEMP: " << temp << "°C" << std::endl;
    });

    std::cout << "✅ Registered TEMPERATURE producer" << std::endl;

    // Monitor clock sync for 8 seconds
    for (int i = 1; i <= 8; i++) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        uint64_t local_time = get_local_timestamp_us();
        uint64_t sync_time = protocol.get_sync_timestamp_us();
        int64_t offset = protocol.get_clock_offset();

        std::cout << "⏰ [" << i << "s] VM1 clock: offset=" << offset
                  << "us (local=" << local_time << " sync=" << sync_time << ")"
                  << std::endl;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "   VM1 TEST COMPLETED" << std::endl;
    std::cout << "========================================" << std::endl;

    protocol.stop_ptp();
    nic.close_impl();
}

// VM2: Speed Sensor (Producer + PTP Slave)
void speed_sensor_vm()
{
    std::cout << "========================================" << std::endl;
    std::cout << "   VM2: SPEED SENSOR (PTP Slave)" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "PID: " << getpid() << std::endl;

    Ethernet::Address vm2_mac;
    vm2_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, 0x12};

    std::cout << "NIC MAC: " << std::hex;
    for (int i = 0; i < 6; i++) {
        std::cout << (i > 0 ? ":" : "") << std::setw(2) << std::setfill('0')
                  << (int)vm2_mac.bytes[i];
    }
    std::cout << std::dec << std::endl;

    RawSocketEngine raw_engine(vm2_mac);
    SharedMemoryEngine shared_engine(vm2_mac);
    InterVMNIC nic(raw_engine, shared_engine);

    if (!nic.open_impl()) {
        std::cerr << "❌ ERROR: Failed to open NIC" << std::endl;
        return;
    }

    InterVMProtocol protocol(&nic, 1002);
    InterVMProtocol::Address sensor_addr(vm2_mac, 1);
    InterVMCommunicator comm(&protocol, sensor_addr);
    InterVMComponent sensor(&comm, sensor_addr, 1002);

    std::cout << "✅ Component ready (origin: 1002)" << std::endl;

    // Inicializar como PTP Slave
    std::cout << "🕐 Initializing PTP Slave (max drift = 100ms, kernel adjustment enabled)..." << std::endl;
    protocol.init_ptp_slave(100000, true);  // Request sync if drift > 100ms, adjust kernel clock

    sync_barrier(3);

    // Registrar produtor de SPEED
    sensor.can_produce(DataType::SPEED, [](uint8_t* value_out, uint16_t& size_out) {
        float speed = 60.0f + (rand() % 50);
        std::memcpy(value_out, &speed, sizeof(float));
        size_out = sizeof(float);
        std::cout << "🚗 VM2 producing SPEED: " << speed << " km/h" << std::endl;
    });

    std::cout << "✅ Registered SPEED producer" << std::endl;

    // Monitor clock sync for 8 seconds
    for (int i = 1; i <= 8; i++) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        uint64_t local_time = get_local_timestamp_us();
        uint64_t sync_time = protocol.get_sync_timestamp_us();
        int64_t offset = protocol.get_clock_offset();

        std::cout << "⏰ [" << i << "s] VM2 clock: offset=" << offset
                  << "us (local=" << local_time << " sync=" << sync_time << ")"
                  << std::endl;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "   VM2 TEST COMPLETED" << std::endl;
    std::cout << "========================================" << std::endl;

    protocol.stop_ptp();
    nic.close_impl();
}

// VM3: Dashboard (Consumer + PTP Slave)
void dashboard_vm()
{
    std::cout << "========================================" << std::endl;
    std::cout << "   VM3: DASHBOARD (PTP Slave)" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "PID: " << getpid() << std::endl;

    Ethernet::Address vm3_mac;
    vm3_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, 0x13};

    std::cout << "NIC MAC: " << std::hex;
    for (int i = 0; i < 6; i++) {
        std::cout << (i > 0 ? ":" : "") << std::setw(2) << std::setfill('0')
                  << (int)vm3_mac.bytes[i];
    }
    std::cout << std::dec << std::endl;

    RawSocketEngine raw_engine(vm3_mac);
    SharedMemoryEngine shared_engine(vm3_mac);
    InterVMNIC nic(raw_engine, shared_engine);

    if (!nic.open_impl()) {
        std::cerr << "❌ ERROR: Failed to open NIC" << std::endl;
        return;
    }

    InterVMProtocol protocol(&nic, 2001);
    InterVMProtocol::Address display_addr(vm3_mac, 1);
    InterVMCommunicator comm(&protocol, display_addr);
    InterVMComponent display(&comm, display_addr, 2001);

    std::cout << "✅ Component ready (origin: 2001)" << std::endl;

    // Inicializar como PTP Slave
    std::cout << "🕐 Initializing PTP Slave (max drift = 100ms, kernel adjustment enabled)..." << std::endl;
    protocol.init_ptp_slave(100000, true);  // Request sync if drift > 100ms, adjust kernel clock

    sync_barrier(3);

    std::cout << "⏳ Giving sensors time to register producers..." << std::endl;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // Declarar interesses
    uint64_t now = protocol.get_sync_timestamp_us();  // Use synchronized time!
    uint64_t TI = now + 500000;      // Start in 500ms
    uint64_t TF = now + 7000000;     // End in 7 seconds

    uint32_t temp_period = 100000;   // 100ms = 10 Hz
    uint32_t speed_period = 50000;   // 50ms = 20 Hz

    std::cout << "\n📢 Declaring interest in TEMPERATURE (period=100ms)" << std::endl;
    display.declare_interest(DataType::TEMPERATURE, temp_period, TI, TF);

    std::cout << "📢 Declaring interest in SPEED (period=50ms)" << std::endl;
    display.declare_interest(DataType::SPEED, speed_period, TI, TF);

    std::cout << "\n--- RECEIVING RESPONSES ---" << std::endl;

    std::map<uint16_t, int> response_counts;
    std::map<uint16_t, std::vector<uint64_t>> sync_timestamps;
    auto start_time = std::chrono::steady_clock::now();

    // Wait for TI window
    std::this_thread::sleep_for(std::chrono::milliseconds(600));

    // Receive responses for 6 seconds
    while (std::chrono::steady_clock::now() - start_time < std::chrono::seconds(6)) {
        ResponseMessage response;

        if (display.receive_response(&response)) {
            uint16_t resp_type, resp_val_size;
            uint32_t resp_origin, resp_seq;
            uint64_t resp_timestamp;

            std::memcpy(&resp_type, &response.type, sizeof(uint16_t));
            std::memcpy(&resp_val_size, &response.value_size, sizeof(uint16_t));
            std::memcpy(&resp_origin, &response.origin, sizeof(uint32_t));
            std::memcpy(&resp_seq, &response.seq_num, sizeof(uint32_t));
            std::memcpy(&resp_timestamp, &response.timestamp, sizeof(uint64_t));

            response_counts[resp_type]++;
            sync_timestamps[resp_type].push_back(resp_timestamp);

            if (resp_type == DataType::TEMPERATURE) {
                float temp = 0.0f;
                if (resp_val_size >= sizeof(float)) {
                    std::memcpy(&temp, response.value, sizeof(float));
                }
                std::cout << "📊 [" << response_counts[resp_type] << "] "
                          << "🌡️  TEMP from VM1"
                          << " seq=" << resp_seq
                          << " → " << temp << "°C"
                          << " @ts=" << resp_timestamp
                          << std::endl;

            } else if (resp_type == DataType::SPEED) {
                float speed = 0.0f;
                if (resp_val_size >= sizeof(float)) {
                    std::memcpy(&speed, response.value, sizeof(float));
                }
                std::cout << "📊 [" << response_counts[resp_type] << "] "
                          << "🚗 SPEED from VM2"
                          << " seq=" << resp_seq
                          << " → " << speed << " km/h"
                          << " @ts=" << resp_timestamp
                          << std::endl;
            }
        }

        // Monitor our own clock sync
        if (response_counts[DataType::TEMPERATURE] % 10 == 0 &&
            response_counts[DataType::TEMPERATURE] > 0) {
            int64_t offset = protocol.get_clock_offset();
            std::cout << "⏰ VM3 clock offset: " << offset << "us" << std::endl;
        }
    }

    // Clock sync analysis
    std::cout << "\n========================================" << std::endl;
    std::cout << "       CLOCK SYNCHRONIZATION ANALYSIS" << std::endl;
    std::cout << "========================================" << std::endl;

    int64_t final_offset = protocol.get_clock_offset();
    std::cout << "Final clock offset: " << final_offset << "us" << std::endl;

    if (std::abs(final_offset) < 10000) {  // < 10ms
        std::cout << "✅ EXCELLENT: Clock synchronized within 10ms" << std::endl;
    } else if (std::abs(final_offset) < 50000) {  // < 50ms
        std::cout << "✅ GOOD: Clock synchronized within 50ms" << std::endl;
    } else if (std::abs(final_offset) < 100000) {  // < 100ms
        std::cout << "⚠️  ACCEPTABLE: Clock synchronized within 100ms" << std::endl;
    } else {
        std::cout << "❌ POOR: Clock offset > 100ms" << std::endl;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "   VM3 TEST COMPLETED" << std::endl;
    std::cout << "   Total TEMP responses: " << response_counts[DataType::TEMPERATURE] << std::endl;
    std::cout << "   Total SPEED responses: " << response_counts[DataType::SPEED] << std::endl;
    std::cout << "========================================" << std::endl;

    protocol.stop_ptp();
    nic.close_impl();
}

int main()
{
    const char* vm_id_env = std::getenv("VM_ID");
    int vm_id = vm_id_env ? std::atoi(vm_id_env) : -1;

    if (vm_id < 0) {
        std::cerr << "ERROR: VM_ID environment variable not set!" << std::endl;
        std::cerr << "Usage: VM_ID=0|1|2|3 ./test_pubsub_inter_ptp" << std::endl;
        std::cerr << "  VM_ID=0 : RSU (Road Sign Unit) - PTP Master" << std::endl;
        std::cerr << "  VM_ID=1 : Temperature Sensor - PTP Slave" << std::endl;
        std::cerr << "  VM_ID=2 : Speed Sensor - PTP Slave" << std::endl;
        std::cerr << "  VM_ID=3 : Dashboard - PTP Slave" << std::endl;
        return 1;
    }

    srand(time(nullptr) + vm_id);

    std::cout << "VM_ID=" << vm_id << std::endl;

    switch (vm_id) {
        case 0:
            rsu_vm();
            break;
        case 1:
            temperature_sensor_vm();
            break;
        case 2:
            speed_sensor_vm();
            break;
        case 3:
            dashboard_vm();
            break;
        default:
            std::cerr << "ERROR: Invalid VM_ID: " << vm_id << std::endl;
            return 1;
    }

    return 0;
}
