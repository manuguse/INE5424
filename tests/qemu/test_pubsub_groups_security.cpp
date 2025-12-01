/**
 * P6: Security and Spatial Groups Test
 *
 * Topology:
 * - 4 RSUs (VM0-VM3): one per quadrant (NORTH, SOUTH, EAST, WEST)
 * - 5 Vehicles (VM4-VM8): migrate between quadrants
 *
 * Features:
 * - PTP clock synchronization
 * - Group management with quadrants
 * - JOIN/KEY_DISTRIBUTION protocol
 * - MAC authentication for INTEREST/RESPONSE
 * - Member timeout detection (10s)
 * - Quadrant migration simulation
 */

#include <iostream>
#include <iomanip>
#include <unistd.h>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <thread>

#include "../../includes/component.h"
#include "../../includes/communicator.h"
#include "../../includes/protocol.h"
#include "../../includes/nic.h"
#include "../../includes/raw_socket_engine.h"
#include "../../includes/shared_memory_engine.h"
#include "../../includes/group_manager.h"

using InterVMNIC = NIC<RawSocketEngine, SharedMemoryEngine>;
using InterVMProtocol = Protocol<InterVMNIC>;
using InterVMCommunicator = Communicator<InterVMProtocol>;
using InterVMComponent = Component<InterVMCommunicator>;

// Helper: get local timestamp
uint64_t get_local_timestamp_us()
{
    auto now = std::chrono::system_clock::now();
    auto duration = now.time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
}

// Barreira de sincronização
void sync_barrier(int num_peers)
{
    std::cout << "🔄 Sync barrier: waiting " << num_peers << " peers..." << std::endl;
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));  // 2s for all VMs to start
    std::cout << "✅ Sync barrier passed" << std::endl;
}

// =============================================================================
// RSU FUNCTIONS (VM0-VM3)
// =============================================================================

void rsu_vm(int vm_id, Quadrant quadrant, uint32_t session_key)
{
    const char* quadrant_names[] = {"NONE", "NORTH", "SOUTH", "EAST", "WEST"};

    std::cout << "========================================" << std::endl;
    std::cout << "   VM" << vm_id << ": RSU " << quadrant_names[quadrant]
              << " (Quadrant " << (int)quadrant << ")" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "PID: " << getpid() << std::endl;
    std::cout << "Session Key: 0x" << std::hex << session_key << std::dec << std::endl;

    // MAC único para RSU (VM0-VM3)
    Ethernet::Address rsu_mac;
    rsu_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, static_cast<uint8_t>(0x10 + vm_id)};

    std::cout << "NIC MAC: " << std::hex;
    for (int i = 0; i < 6; i++) {
        std::cout << (i > 0 ? ":" : "") << std::setw(2) << std::setfill('0')
                  << (int)rsu_mac.bytes[i];
    }
    std::cout << std::dec << std::endl;

    // Criar engines e NIC
    RawSocketEngine raw_engine(rsu_mac);
    SharedMemoryEngine shared_engine(rsu_mac);
    InterVMNIC nic(raw_engine, shared_engine, true, quadrant);  // is_rsu=true

    if (!nic.open_impl()) {
        std::cerr << "❌ ERROR: Failed to open NIC" << std::endl;
        return;
    }

    // Criar Protocol com GroupManager
    uint32_t origin = vm_id;  // origin = VM ID para RSUs
    InterVMProtocol protocol(&nic, origin, true, quadrant);  // is_rsu=true
    InterVMProtocol::Address rsu_addr(rsu_mac, 1);
    InterVMCommunicator comm(&protocol, rsu_addr);
    InterVMComponent rsu(&comm, rsu_addr, origin);

    std::cout << "✅ RSU Component ready (origin: " << origin << ")" << std::endl;

    // Definir session key no GroupManager
    protocol.get_group_manager().set_session_key(session_key);
    std::cout << "✅ Session key set: 0x" << std::hex << session_key << std::dec << std::endl;

    // Inicializar como PTP Master (apenas VM0) ou Slave (VM1-3)
    if (vm_id == 0) {
        std::cout << "🕐 Initializing as PTP Master (absolute time reference)..." << std::endl;
        protocol.init_ptp_master(1000000, false);  // Sync every 1s, no kernel adjust
    } else {
        std::cout << "🕐 Initializing as PTP Slave (sync with VM0)..." << std::endl;
        protocol.init_ptp_slave(100000, false);  // Max drift 100ms, no kernel adjust
    }

    // Inicializar thread de timeout de membros
    protocol.init_member_timeout_thread();

    sync_barrier(8);  // Wait for 4 RSUs + 5 vehicles

    std::cout << "✅ RSU running - ready to accept JOIN messages" << std::endl;
    std::cout << "🔄 RSU will run for 15 seconds..." << std::endl;

    // Keep RSU active for 15 seconds
    for (int i = 1; i <= 15; i++) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        int member_count = protocol.get_group_manager().member_count();

        std::cout << "⏰ [" << i << "s] RSU " << quadrant_names[quadrant]
                  << ": members=" << member_count
                  << " offset=" << protocol.get_clock_offset() << "us";

        if (protocol.is_synchronized()) {
            std::cout << " (SYNCED)";
        }
        std::cout << std::endl;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "   VM" << vm_id << " RSU STOPPING" << std::endl;
    std::cout << "========================================" << std::endl;

    // Cleanup - let destructors handle shutdown
    protocol.stop_member_timeout_thread();
    protocol.stop_ptp();
    nic.close_impl();

    std::cout << "✅ VM" << vm_id << " RSU shutdown complete" << std::endl;
    
    // Return to allow destructors to run cleanly
    return;
}

// =============================================================================
// VEHICLE FUNCTIONS (VM4-VM8)
// =============================================================================

void vehicle_vm(int vm_id, Quadrant initial_quadrant)
{
    const char* quadrant_names[] = {"NONE", "NORTH", "SOUTH", "EAST", "WEST"};

    std::cout << "========================================" << std::endl;
    std::cout << "   VM" << vm_id << ": VEHICLE " << (vm_id - 3)
              << " (Initial: " << quadrant_names[initial_quadrant] << ")" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "PID: " << getpid() << std::endl;

    // MAC único para veículo (VM4-VM8)
    Ethernet::Address vehicle_mac;
    vehicle_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, static_cast<uint8_t>(0x10 + vm_id)};

    std::cout << "NIC MAC: " << std::hex;
    for (int i = 0; i < 6; i++) {
        std::cout << (i > 0 ? ":" : "") << std::setw(2) << std::setfill('0')
                  << (int)vehicle_mac.bytes[i];
    }
    std::cout << std::dec << std::endl;

    // Criar engines e NIC
    RawSocketEngine raw_engine(vehicle_mac);
    SharedMemoryEngine shared_engine(vehicle_mac);
    InterVMNIC nic(raw_engine, shared_engine, false, initial_quadrant);  // is_rsu=false

    if (!nic.open_impl()) {
        std::cerr << "❌ ERROR: Failed to open NIC" << std::endl;
        return;
    }

    // Criar Protocol
    uint32_t origin = 1000 + vm_id;  // origin = 1004-1008 para veículos
    InterVMProtocol protocol(&nic, origin, false, initial_quadrant);  // is_rsu=false
    InterVMProtocol::Address vehicle_addr(vehicle_mac, 1);
    InterVMCommunicator comm(&protocol, vehicle_addr);
    InterVMComponent vehicle(&comm, vehicle_addr, origin);

    std::cout << "✅ Vehicle Component ready (origin: " << origin << ")" << std::endl;

    // Inicializar como PTP Slave
    std::cout << "🕐 Initializing as PTP Slave..." << std::endl;
    protocol.init_ptp_slave(100000, false);  // Max drift 100ms

    sync_barrier(8);  // Wait for all VMs

    // Wait for PTP synchronization
    std::cout << "🔄 Waiting for PTP synchronization..." << std::endl;
    for (int i = 0; i < 5 && !protocol.is_synchronized(); i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    if (!protocol.is_synchronized()) {
        std::cerr << "⚠️  Warning: PTP not synchronized yet" << std::endl;
    } else {
        std::cout << "✅ PTP synchronized (offset=" << protocol.get_clock_offset() << "us)" << std::endl;
    }

    // Send JOIN to current quadrant
    std::cout << "📡 Sending JOIN to quadrant " << quadrant_names[initial_quadrant] << "..." << std::endl;
    protocol.send_join(initial_quadrant);

    // Wait for KEY_DISTRIBUTION
    std::cout << "🔄 Waiting for KEY_DISTRIBUTION..." << std::endl;
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));

    uint32_t session_key = protocol.get_group_manager().get_session_key();
    if (session_key != 0) {
        std::cout << "✅ Received session key: 0x" << std::hex << session_key << std::dec << std::endl;
    } else {
        std::cout << "⚠️  No session key received yet" << std::endl;
    }

    // Register producer (TEMPERATURE or SPEED based on VM ID)
    if ((vm_id % 2) == 0) {
        // Even VMs: Temperature producers
        vehicle.can_produce(DataType::TEMPERATURE, [vm_id](uint8_t* value_out, uint16_t& size_out) {
            float temp = 20.0f + (vm_id % 10) + (rand() % 50) / 10.0f;
            std::memcpy(value_out, &temp, sizeof(float));
            size_out = sizeof(float);
            std::cout << "🌡️  VM" << vm_id << " producing TEMP: " << temp << "°C" << std::endl;
        });
        std::cout << "✅ Registered TEMPERATURE producer" << std::endl;
    } else {
        // Odd VMs: Speed producers
        vehicle.can_produce(DataType::SPEED, [vm_id](uint8_t* value_out, uint16_t& size_out) {
            uint32_t speed = 50 + (vm_id % 5) * 10 + (rand() % 20);
            std::memcpy(value_out, &speed, sizeof(uint32_t));
            size_out = sizeof(uint32_t);
            std::cout << "🚗 VM" << vm_id << " producing SPEED: " << speed << " km/h" << std::endl;
        });
        std::cout << "✅ Registered SPEED producer" << std::endl;
    }

    // Declare interest in other data type
    if ((vm_id % 2) == 0) {
        // Even VMs interested in SPEED
        vehicle.declare_interest(DataType::SPEED, Period::INTER_VM_100MS, 0, UINT64_MAX);
        std::cout << "✅ Declared interest in SPEED" << std::endl;
    } else {
        // Odd VMs interested in TEMPERATURE
        vehicle.declare_interest(DataType::TEMPERATURE, Period::INTER_VM_100MS, 0, UINT64_MAX);
        std::cout << "✅ Declared interest in TEMPERATURE" << std::endl;
    }

    // Run for 12 seconds, then simulate migration at 6s
    for (int i = 1; i <= 12; i++) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        // Simulate quadrant migration at 6 seconds
        if (i == 6) {
            Quadrant new_quadrant = static_cast<Quadrant>(((initial_quadrant - 1 + 1) % 4) + 1);  // Next quadrant
            std::cout << "\n🔄 [MIGRATION] Changing quadrant: " << quadrant_names[initial_quadrant]
                      << " → " << quadrant_names[new_quadrant] << std::endl;

            nic.set_quadrant(new_quadrant);
            protocol.get_group_manager().set_session_key(0);  // Clear old key

            std::this_thread::sleep_for(std::chrono::milliseconds(200));

            protocol.send_join(new_quadrant);
            std::cout << "📡 Sent JOIN to new quadrant" << std::endl;

            std::this_thread::sleep_for(std::chrono::milliseconds(1000));

            session_key = protocol.get_group_manager().get_session_key();
            if (session_key != 0) {
                std::cout << "✅ Received new session key: 0x" << std::hex << session_key << std::dec << std::endl;
            }
        }

        std::cout << "⏰ [" << i << "s] VM" << vm_id << " in quadrant "
                  << quadrant_names[nic.get_quadrant()]
                  << " (session_key=0x" << std::hex << protocol.get_group_manager().get_session_key()
                  << std::dec << ")" << std::endl;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "   VM" << vm_id << " VEHICLE STOPPING" << std::endl;
    std::cout << "========================================" << std::endl;

    // Cleanup
    protocol.stop_ptp();
    nic.close_impl();

    std::cout << "✅ VM" << vm_id << " VEHICLE shutdown complete" << std::endl;
    
    // Return to allow destructors to run cleanly
    return;
}

// =============================================================================
// MAIN
// =============================================================================

int main(int argc, char* argv[])
{
    // Get VM_ID from environment variable (set by init script)
    const char* vm_id_env = std::getenv("VM_ID");
    if (!vm_id_env) {
        std::cerr << "ERROR: VM_ID environment variable not set" << std::endl;
        return 1;
    }

    int vm_id = std::atoi(vm_id_env);

    std::cout << "========================================" << std::endl;
    std::cout << "   P6: SECURITY AND SPATIAL GROUPS" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "VM ID: " << vm_id << std::endl;
    std::cout << "Interface: eth0 (inter-VM)" << std::endl;
    std::cout << "Protocol: PTP + JOIN + KEY_DIST + MAC" << std::endl;
    std::cout << std::endl;

    // Seed random
    srand(time(nullptr) + vm_id);

    // Determine role based on VM ID
    if (vm_id >= 0 && vm_id <= 3) {
        // RSUs: VM0-VM3 (one per quadrant)
        Quadrant quadrant = static_cast<Quadrant>(vm_id + 1);  // 1=NORTH, 2=SOUTH, 3=EAST, 4=WEST

        // Different session keys per quadrant (hardcoded for demo)
        uint32_t session_keys[] = {0xAAAA1111, 0xBBBB2222, 0xCCCC3333, 0xDDDD4444};
        uint32_t session_key = session_keys[vm_id];

        rsu_vm(vm_id, quadrant, session_key);
    } else if (vm_id >= 4 && vm_id <= 8) {
        // Vehicles: VM4-VM8
        // Start in different quadrants
        Quadrant initial_quadrants[] = {QUADRANT_NORTH, QUADRANT_SOUTH, QUADRANT_EAST, QUADRANT_WEST, QUADRANT_NORTH};
        Quadrant initial_quadrant = initial_quadrants[vm_id - 4];

        vehicle_vm(vm_id, initial_quadrant);
    } else {
        std::cerr << "ERROR: Invalid VM_ID: " << vm_id << std::endl;
        std::cerr << "Valid range: 0-8 (0-3=RSUs, 4-8=Vehicles)" << std::endl;
        return 1;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "   P6 TEST COMPLETED" << std::endl;
    std::cout << "========================================" << std::endl;

    return 0;
}
