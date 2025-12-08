/**
 * P6: Security and Spatial Groups Test
 *
 * Topology:
 * - 4 RSUs (VM0-VM3): one per quadrant (NORTH, SOUTH, EAST, WEST)
 * - N Vehicles (VM4+): distributed across quadrants
 *
 * Architecture:
 * - RSU: NIC + Protocol (RSU mode)
 * - Vehicle: Gateway (NIC + Protocol + IPC) + Component (forked process)
 *
 * Flow:
 * 1. RSUs start and synchronize PTP (RSU0 is Master)
 * 2. RSUs move to their quadrants
 * 3. Vehicles start: Gateway forks Component process
 * 4. Vehicles: PTP sync -> JOIN -> receive KEYDIST -> Components exchange INTEREST/RESPONSE
 * 5. NIC rotates quadrants for vehicles
 * 6. Run for TEST_DURATION_S seconds
 */

#include <iostream>
#include <iomanip>
#include <unistd.h>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <atomic>
#include <vector>
#include <sys/wait.h>

#include "../../includes/protocol.h"
#include "../../includes/nic.h"
#include "../../includes/raw_socket_engine.h"
#include "../../includes/shared_memory_engine.h"
#include "../../includes/ipc.h"
#include "../../includes/communicator.h"
#include "../../includes/message.h"
#include "../../includes/debug.h"
// Note: rsu.h is included via nic.h (provides Quadrant enum and RSU class)

// =============================================================================
// TEST CONFIGURATION
// =============================================================================

static constexpr int NUM_RSUS = 4;
static constexpr int NUM_VEHICLES = 10;  // 10 veículos conforme plano original
static constexpr int TOTAL_VMS = NUM_RSUS + NUM_VEHICLES;  // 14 VMs

static constexpr int TEST_DURATION_S = 45;
static constexpr int RSU_SYNC_PHASE_S = 5;
static constexpr int PTP_INTERVAL_MS = 1000;  // Reduzido para mais chances de JOIN

// =============================================================================
// TYPE ALIASES
// =============================================================================

using MyNIC = NIC<RawSocketEngine, SharedMemoryEngine>;
using MyProtocol = Protocol<MyNIC>;
using MyCommunicator = Communicator<IPC>;
using MyMessage = Message<IPC>;

// =============================================================================
// HELPER FUNCTIONS
// =============================================================================

const char* quadrant_name(Quadrant q) {
    switch (q) {
        case QUADRANT_NORTH: return "NORTH";
        case QUADRANT_SOUTH: return "SOUTH";
        case QUADRANT_EAST:  return "EAST";
        case QUADRANT_WEST:  return "WEST";
        default: return "NONE";
    }
}

void print_header(int vm_id, const char* role, Quadrant quadrant) {
    std::cout << "========================================" << std::endl;
    std::cout << "   VM" << vm_id << ": " << role << std::endl;
    std::cout << "   Quadrant: " << quadrant_name(quadrant) << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "PID: " << getpid() << std::endl;
}

Ethernet::Address make_mac(int vm_id) {
    Ethernet::Address mac;
    mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, static_cast<uint8_t>(0x10 + vm_id)};
    return mac;
}

void print_mac(const Ethernet::Address& mac) {
    std::cout << "MAC: " << std::hex;
    for (int i = 0; i < 6; i++) {
        std::cout << (i > 0 ? ":" : "") << std::setw(2) << std::setfill('0')
                  << static_cast<int>(mac.bytes[i]);
    }
    std::cout << std::dec << std::endl;
}

// =============================================================================
// RSU FUNCTION (VM0-VM3)
// =============================================================================

void run_rsu(int vm_id) {
    Quadrant my_quadrant = static_cast<Quadrant>(vm_id + 1);

    print_header(vm_id, "RSU", my_quadrant);

    Ethernet::Address mac = make_mac(vm_id);
    print_mac(mac);

    // Create engines and NIC (QUADRANT_NONE during sync phase)
    RawSocketEngine raw_engine(mac);
    SharedMemoryEngine shared_engine(mac);
    MyNIC nic(raw_engine, shared_engine, true, QUADRANT_NONE);

    if (!nic.open()) {
        std::cerr << "ERROR: Failed to open NIC" << std::endl;
        return;
    }
    std::cout << "NIC opened" << std::endl;

    // Create RSU object
    RSU rsu(vm_id, my_quadrant);
    std::cout << "RSU created with session_key=0x" << std::hex
              << rsu.get_session_key() << std::dec << std::endl;

    // Create Protocol (RSU mode)
    MyProtocol protocol(&nic, &rsu, PTP_INTERVAL_MS);
    std::cout << "Protocol created (RSU mode)" << std::endl;

    // Start communication threads
    protocol.init_comm_threads();
    std::cout << "Communication threads started" << std::endl;

    // ===========================================
    // PHASE 1: RSU Synchronization
    // ===========================================
    std::cout << "\n--- PHASE 1: RSU Synchronization (" << RSU_SYNC_PHASE_S << "s) ---" << std::endl;

    if (vm_id == 0) {
        std::cout << "I am PTP MASTER (origin=0)" << std::endl;
    } else {
        std::cout << "I am PTP SLAVE (waiting for sync from RSU0)" << std::endl;
    }

    for (int i = 0; i < RSU_SYNC_PHASE_S; i++) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        if (vm_id == 0) {
            std::cout << "[" << (i+1) << "s] MASTER sending PTP..." << std::endl;
        } else {
            if (protocol.is_synchronized()) {
                std::cout << "[" << (i+1) << "s] SYNCHRONIZED! offset="
                          << protocol.get_clock_offset() << "us" << std::endl;
            } else {
                std::cout << "[" << (i+1) << "s] Waiting for PTP..." << std::endl;
            }
        }
    }

    // ===========================================
    // PHASE 2: Move to assigned quadrant
    // ===========================================
    std::cout << "\n--- PHASE 2: Moving to quadrant " << quadrant_name(my_quadrant) << " ---" << std::endl;
    nic.set_quadrant(my_quadrant);
    rsu.set_quadrant(my_quadrant);
    std::cout << "Quadrant set. Ready to accept vehicles." << std::endl;

    // ===========================================
    // PHASE 3: Run test
    // ===========================================
    std::cout << "\n--- PHASE 3: Test running (" << TEST_DURATION_S << "s) ---" << std::endl;

    for (int i = 0; i < TEST_DURATION_S; i++) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        size_t members = rsu.member_count();
        std::cout << "[" << (i+1) << "s] RSU " << quadrant_name(my_quadrant)
                  << " | members=" << members;

        if (vm_id != 0 && protocol.is_synchronized()) {
            std::cout << " | offset=" << protocol.get_clock_offset() << "us";
        }
        std::cout << std::endl;
    }

    // ===========================================
    // Shutdown
    // ===========================================
    std::cout << "\n--- SHUTDOWN ---" << std::endl;
    protocol.stop_comm_threads();
    nic.close();
    std::cout << "RSU VM" << vm_id << " stopped." << std::endl;
}

// =============================================================================
// COMPONENT PROCESS (forked from vehicle)
// =============================================================================

void run_component(int vm_id, int component_id) {
    // IMPORTANT: Use std::cout directly here, NOT Debug::log!
    // After fork(), if parent thread was holding Debug::s_mutex, child inherits
    // it locked, causing deadlock. Use raw cout until we're sure child is running.
    std::cout << "[Component " << component_id << "] Started (PID: " << getpid() << ")" << std::endl;
    std::cout.flush();

    // Determine data types based on component ID
    uint16_t my_data_type = static_cast<uint16_t>((component_id % 4) + 1);  // 1-4
    uint16_t interest_type = static_cast<uint16_t>(((component_id + 1) % 4) + 1);  // Different type

    std::cout << "[Component " << component_id << "] Produces type " << my_data_type
              << ", interested in type " << interest_type << std::endl;
    std::cout.flush();

    // Attach to IPC (shared memory already created by Gateway/Protocol)
    uint16_t my_port = static_cast<uint16_t>(100 + component_id);

    std::cout << "[Component " << component_id << "] Calling IPC::attach(" << my_port << ")..." << std::endl;
    std::cout.flush();

    int attach_result = -1;
    try {
        attach_result = IPC::attach(my_port);
    } catch (const std::exception& e) {
        std::cerr << "[Component " << component_id << "] IPC::attach() exception: " << e.what() << std::endl;
        return;
    }

    if (attach_result < 0) {
        std::cerr << "[Component " << component_id << "] Failed to attach to IPC (returned " << attach_result << ")" << std::endl;
        return;
    }
    std::cout << "[Component " << component_id << "] Attached to IPC on port " << my_port << " (idx=" << attach_result << ")" << std::endl;
    std::cout.flush();

    // Create IPC instance (usa membros static configurados pelo attach)
    IPC ipc;

    // Create Communicator (Component -> IPC -> Gateway -> Network)
    // produced_type: tipo que este Component produz (aceita INTEREST para este tipo)
    // required_type: tipo que este Component quer (aceita RESPONSE deste tipo)
    std::cout << "[Component " << component_id << "] Creating Communicator..." << std::endl;
    std::cout.flush();

    MyCommunicator communicator(&ipc, my_port, my_data_type, interest_type);

    std::cout << "[Component " << component_id << "] Communicator created!" << std::endl;
    std::cout.flush();

    int messages_sent = 0;
    int messages_received = 0;

    // Main loop - send INTEREST periodically and check for responses
    for (int i = 0; i < TEST_DURATION_S && communicator.is_running(); i++) {
        // Send INTEREST every 2 seconds
        if (i % 2 == 0) {
            // Get synchronized timestamp from IPC
            uint64_t timestamp = communicator.get_sync_timestamp_us();

            // Payload: just component_id for identification
            uint8_t payload_data[4];
            std::memcpy(payload_data, &component_id, sizeof(int));
            MyMessage payload(payload_data, sizeof(payload_data));

            // Send INTEREST for the type we're interested in
            bool sent = communicator.send(
                my_port,                              // origin
                timestamp,                            // timestamp
                MyCommunicator::MSG_INTEREST,         // msg_type
                interest_type,                        // data_type (what we want)
                1000000,                              // period (1s in us)
                0,                                    // session_key (will be filled by Gateway)
                payload
            );

            if (sent) {
                messages_sent++;
                std::cout << "[Component " << component_id << "] @" << timestamp << "us SEND INTEREST type="
                          << interest_type << " (total=" << messages_sent << ")" << std::endl;
                std::cout.flush();
            }
        }

        // Try to receive any messages (non-blocking)
        MyCommunicator::QueuedMessage msg;
        while (communicator.try_receive(&msg)) {
            messages_received++;
            uint64_t local_ts = communicator.get_sync_timestamp_us();
            int64_t delay_us = static_cast<int64_t>(local_ts) - static_cast<int64_t>(msg.timestamp);
            std::cout << "[Component " << component_id << "] RECV local_ts=" << local_ts
                      << "us msg_ts=" << msg.timestamp << "us delay=" << delay_us << "us"
                      << " msg_type=" << static_cast<int>(msg.type)
                      << " data_type=" << msg.data_type
                      << " (total=" << messages_received << ")" << std::endl;
            std::cout.flush();

            // If we receive INTEREST for what we produce, send RESPONSE
            if (msg.type == MyCommunicator::MSG_INTEREST && msg.data_type == my_data_type) {
                uint64_t timestamp = communicator.get_sync_timestamp_us();
                uint8_t response_data[8] = {0};
                response_data[0] = static_cast<uint8_t>(component_id);  // Who produced it
                MyMessage response_payload(response_data, sizeof(response_data));

                communicator.send(
                    my_port,
                    timestamp,
                    MyCommunicator::MSG_RESPONSE,
                    my_data_type,                     // data_type (what we produce)
                    1000000,
                    msg.session_key,                  // Use same session_key
                    response_payload
                );
                std::cout << "[Component " << component_id << "] @" << timestamp << "us SEND RESPONSE type="
                          << my_data_type << std::endl;
                std::cout.flush();
            }
        }

        std::this_thread::sleep_for(std::chrono::seconds(1));
    }

    std::cout << "[Component " << component_id << "] Finished. TX=" << messages_sent << " RX=" << messages_received << std::endl;
    std::cout.flush();

    // IMPORTANT: Order matters here!
    // 1. shutdown() tells receiver_thread to stop
    // 2. Communicator destructor (when going out of scope) joins receiver_thread
    // 3. ONLY THEN detach from IPC (unmap shared memory)
    // If we detach before receiver_thread exits, it crashes accessing unmapped memory!
    communicator.shutdown();
    // Let communicator destructor run first (joins receiver_thread)
}

// Destructor of communicator runs here, joining receiver_thread
// IPC::detach() is called automatically when process exits

// =============================================================================
// VEHICLE FUNCTION (VM4+)
// =============================================================================

void run_vehicle(int vm_id) {
    // Initial quadrant based on VM ID
    int vehicle_index = vm_id - NUM_RSUS;
    Quadrant my_quadrant = static_cast<Quadrant>((vehicle_index % 4) + 1);

    print_header(vm_id, "VEHICLE", my_quadrant);

    Ethernet::Address mac = make_mac(vm_id);
    print_mac(mac);

    // Create engines and NIC
    RawSocketEngine raw_engine(mac);
    SharedMemoryEngine shared_engine(mac);
    MyNIC nic(raw_engine, shared_engine, false, my_quadrant);

    if (!nic.open()) {
        std::cerr << "ERROR: Failed to open NIC" << std::endl;
        return;
    }
    std::cout << "NIC opened" << std::endl;

    // Create Protocol (Vehicle/Gateway mode)
    uint32_t origin = 1000 + vm_id;
    MyProtocol protocol(&nic, origin);
    std::cout << "Protocol created (Vehicle mode, origin=" << origin << ")" << std::endl;

    // Wait for RSUs to synchronize first
    std::cout << "\n--- Waiting for RSUs to sync (" << RSU_SYNC_PHASE_S << "s) ---" << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(RSU_SYNC_PHASE_S));

    // Start communication threads (Gateway: Protocol + IPC)
    protocol.init_comm_threads();
    std::cout << "Gateway threads started" << std::endl;

    // ===========================================
    // Fork Component process
    // ===========================================
    std::cout << "\n--- Forking Component process ---" << std::endl;

    pid_t component_pid = fork();

    if (component_pid == 0) {
        // Child process: Component
        // CRITICAL: Reset Debug mutex immediately after fork to avoid deadlock!
        // If parent thread was holding Debug::s_mutex, child inherits it locked.
        Debug::reset_after_fork();
        run_component(vm_id, vehicle_index);
        exit(0);
    } else if (component_pid < 0) {
        std::cerr << "ERROR: Failed to fork Component process" << std::endl;
        protocol.stop_comm_threads();
        nic.close();
        return;
    }

    std::cout << "Component forked (PID: " << component_pid << ")" << std::endl;

    // Enable quadrant rotation
    nic.start_quadrant_rotation();
    std::cout << "Quadrant rotation enabled" << std::endl;

    // ===========================================
    // Gateway main loop
    // ===========================================
    std::cout << "\n--- GATEWAY RUNNING (" << TEST_DURATION_S << "s) ---" << std::endl;

    Quadrant last_quadrant = my_quadrant;

    for (int i = 0; i < TEST_DURATION_S; i++) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        Quadrant current_quadrant = nic.get_quadrant();

        // Detect quadrant change
        if (current_quadrant != last_quadrant) {
            std::cout << "\n*** QUADRANT CHANGED: " << quadrant_name(last_quadrant)
                      << " -> " << quadrant_name(current_quadrant) << " ***\n" << std::endl;
            last_quadrant = current_quadrant;
        }

        // Print status
        std::cout << "[" << (i+1) << "s] Gateway VM" << vm_id
                  << " | Q=" << quadrant_name(current_quadrant)
                  << " | sync=" << (protocol.is_synchronized() ? "Y" : "N")
                  << " | key=0x" << std::hex << protocol.get_session_key() << std::dec;

        if (protocol.is_synchronized()) {
            std::cout << " | off=" << protocol.get_clock_offset() << "us";
        }
        std::cout << std::endl;
    }

    // ===========================================
    // Shutdown
    // ===========================================
    std::cout << "\n--- SHUTDOWN ---" << std::endl;

    // Stop quadrant rotation
    nic.stop_quadrant_rotation();

    // Wait for Component process to finish
    std::cout << "Waiting for Component process..." << std::endl;
    int status;
    waitpid(component_pid, &status, 0);
    std::cout << "Component process finished" << std::endl;

    // Stop Gateway
    protocol.stop_comm_threads();
    nic.close();

    std::cout << "Vehicle VM" << vm_id << " stopped." << std::endl;
}

// =============================================================================
// MAIN
// =============================================================================

int main(int argc, char* argv[]) {
    const char* vm_id_env = std::getenv("VM_ID");
    if (!vm_id_env) {
        std::cerr << "ERROR: VM_ID environment variable not set" << std::endl;
        std::cerr << "Usage: VM_ID=<0-" << (TOTAL_VMS - 1) << "> " << argv[0] << std::endl;
        return 1;
    }

    int vm_id = std::atoi(vm_id_env);

    std::cout << "========================================" << std::endl;
    std::cout << "   P6: SECURITY AND SPATIAL GROUPS" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "VM ID: " << vm_id << std::endl;
    std::cout << "Config: " << NUM_RSUS << " RSUs, " << NUM_VEHICLES << " Vehicles" << std::endl;
    std::cout << "Test duration: " << TEST_DURATION_S << "s" << std::endl;
    std::cout << std::endl;

    srand(time(nullptr) + vm_id);

    if (vm_id >= 0 && vm_id < NUM_RSUS) {
        run_rsu(vm_id);
    } else if (vm_id >= NUM_RSUS && vm_id < TOTAL_VMS) {
        run_vehicle(vm_id);
    } else {
        std::cerr << "ERROR: Invalid VM_ID: " << vm_id << std::endl;
        std::cerr << "Valid range: 0-" << (TOTAL_VMS - 1) << std::endl;
        std::cerr << "  0-" << (NUM_RSUS - 1) << ": RSUs" << std::endl;
        std::cerr << "  " << NUM_RSUS << "-" << (TOTAL_VMS - 1) << ": Vehicles" << std::endl;
        return 1;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "   P6 TEST COMPLETED" << std::endl;
    std::cout << "========================================" << std::endl;

    return 0;
}
