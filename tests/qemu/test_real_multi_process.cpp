#include <iostream>
#include <iomanip>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <fstream>
#include <chrono>
#include <thread>
#include "../../includes/shared_memory_engine.h"
#include "../../includes/nic.h"
#include "../../includes/protocol.h"
#include "../../includes/communicator.h"
#include "../../includes/engines.h"

// Type aliases for the real test
using TestNIC = NIC<MockRawEngine, SharedMemoryEngine>;
using TestProtocol = Protocol<TestNIC>;
using TestCommunicator = Communicator<TestProtocol>;

// Function to create configured engines for each process
std::pair<MockRawEngine*, SharedMemoryEngine*> create_engines_for_process(int process_id)
{
    // Configure MAC address for this process
    TestNIC::Address process_mac;
    process_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x00, static_cast<uint8_t>(process_id)};

    MockRawEngine* raw_engine = new MockRawEngine(process_mac);
    SharedMemoryEngine* shared_engine = new SharedMemoryEngine(process_mac);

    return std::make_pair(raw_engine, shared_engine);
}

void cleanup_shared_resources()
{
    // Cleanup shared memory and semaphores
    shm_unlink("/automotive_vm_shm");
    sem_unlink("/automotive_vm_sem");
}

// Function to setup logging for each process
void setup_logging(int process_id, bool is_sender)
{
    std::string log_filename;
    if (is_sender) {
        log_filename = "/tmp/logs/shared_mem/process_1_sender.log";
    } else {
        log_filename = "/tmp/logs/shared_mem/process_" + std::to_string(process_id) + "_receiver.log";
    }

    // Redirect stdout to log file
    freopen(log_filename.c_str(), "w", stdout);
    setbuf(stdout, NULL); // Make stdout unbuffered for real-time logging
}

// Sender process (process 1)
void sender_process()
{
    setup_logging(1, true);

    std::cout << "=== SENDER PROCESS (Process 1) STARTED ===" << std::endl;
    std::cout << "PID: " << getpid() << std::endl;

    // Create engines with configured MAC for process 1
    auto engines = create_engines_for_process(1);
    MockRawEngine* raw_engine = engines.first;
    SharedMemoryEngine* shared_engine = engines.second;

    // Create NIC instance (singleton per process, not global)
    TestNIC nic(*raw_engine, *shared_engine);
    std::cout << "[TEST] Created NIC at address: " << &nic << std::endl;

    if (!nic.open_impl()) {
        std::cout << "ERROR: Failed to open NIC" << std::endl;
        delete raw_engine;
        delete shared_engine;
        return;
    }

    // Create Protocol instance for this process
    TestProtocol protocol(&nic);

    // Setup sender address (MAC ending in 01, port 1)
    TestNIC::Address sender_mac;
    sender_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x01};
    TestProtocol::Address sender_addr(sender_mac);

    // Create Communicator (each process has its own Communicator instance)
    TestCommunicator sender(&protocol, sender_addr);

    std::cout << "Sender ready - MAC: AA:BB:CC:DD:00:01, port: " << sender_addr.port << std::endl;

    // Give receivers time to start
    std::this_thread::sleep_for(std::chrono::seconds(3));

    std::cout << "=== STARTING MESSAGE TRANSMISSION ===" << std::endl;

    // 1. Send 3 directed messages to each receiver process (2-5)
    std::cout << "\n--- Sending DIRECTED messages ---" << std::endl;
    for (int receiver_id = 2; receiver_id <= 5; ++receiver_id) {
        TestNIC::Address receiver_mac;
        receiver_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x00, static_cast<uint8_t>(receiver_id)};
        TestProtocol::Address receiver_addr(receiver_mac);

        for (int msg_num = 1; msg_num <= 3; ++msg_num) {
            std::string msg_content = "Directed msg " + std::to_string(msg_num) +
                                      " to process " + std::to_string(receiver_id);
            Message msg(1000 + receiver_id * 10 + msg_num, msg_content.c_str(), msg_content.size());

            if (sender.send_to(receiver_addr, &msg)) {
                std::cout << "SENT: '" << msg_content << "'" << std::endl;
            } else {
                std::cout << "FAILED to send directed message " << msg_num
                          << " to process " << receiver_id << std::endl;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    // 2. Send 3 broadcast messages to all processes in the VM
    // Now we can use true broadcast - one message reaches all receivers
    std::cout << "\n--- Sending BROADCAST messages ---" << std::endl;

    // Create VM broadcast address: AA:BB:CC:DD:00:FF with port 0xFF (255)
    // This goes via SharedMemory (not RAW) since it matches our VM prefix
    TestNIC::Address broadcast_mac;
    broadcast_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0xFF};  // VM broadcast MAC
    TestProtocol::Address broadcast_addr(broadcast_mac);  // Port = 0xFF (last byte of MAC)

    for (int msg_num = 1; msg_num <= 3; ++msg_num) {
        std::string msg_content = "Broadcast msg " + std::to_string(msg_num) + " to all";
        Message msg(2000 + msg_num, msg_content.c_str(), msg_content.size());

        if (sender.send_to(broadcast_addr, &msg)) {
            std::cout << "BROADCAST SENT (1 msg -> ALL): '" << msg_content << "'" << std::endl;
        } else {
            std::cout << "FAILED to send broadcast message " << msg_num << std::endl;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    // Wait a bit before cleanup
    std::this_thread::sleep_for(std::chrono::seconds(2));

    nic.close_impl();

    // Cleanup engines
    delete raw_engine;
    delete shared_engine;

    std::cout << "=== SENDER PROCESS COMPLETED ===" << std::endl;
}

// Receiver process (processes 2-5)
void receiver_process(int process_id)
{
    setup_logging(process_id, false);

    std::cout << "=== RECEIVER PROCESS " << process_id << " STARTED ===" << std::endl;
    std::cout << "PID: " << getpid() << std::endl;

    // Create engines with configured MAC for this process
    auto engines = create_engines_for_process(process_id);
    MockRawEngine* raw_engine = engines.first;
    SharedMemoryEngine* shared_engine = engines.second;

    // Create NIC instance (singleton per process, not global)
    TestNIC nic(*raw_engine, *shared_engine);
    std::cout << "[TEST] Created NIC at address: " << &nic << std::endl;

    if (!nic.open_impl()) {
        std::cout << "ERROR: Failed to open NIC" << std::endl;
        delete raw_engine;
        delete shared_engine;
        return;
    }

    // Create Protocol instance for this process
    TestProtocol protocol(&nic);

    // Setup receiver address (MAC ending in process_id, port = process_id)
    TestNIC::Address receiver_mac;
    receiver_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x00, static_cast<uint8_t>(process_id)};
    TestProtocol::Address receiver_addr(receiver_mac);

    // Create Communicator (each process has its own Communicator instance)
    TestCommunicator receiver(&protocol, receiver_addr);

    std::cout << "Process " << process_id << " preparing to receive - MAC: AA:BB:CC:DD:00:0" << process_id << std::endl;

    // Listen for messages for 15 seconds
    auto start_time = std::chrono::steady_clock::now();
    int received_count = 0;

    while (std::chrono::steady_clock::now() - start_time < std::chrono::seconds(15)) {
        Message msg;
        if (receiver.receive(&msg)) {
            received_count++;

            auto recv_time = std::chrono::high_resolution_clock::now();
            auto timestamp = std::chrono::duration_cast<std::chrono::microseconds>(
                recv_time.time_since_epoch()).count();

            std::cout << "[Communicator] Message received #" << received_count << ": '";
            for (int i = 0; i < msg.size && i < 100; ++i) {
                std::cout << static_cast<char>(msg.payload[i]);
            }
            std::cout << "'" << std::endl;

        } else {
            // Small sleep to avoid busy waiting
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    nic.close_impl();

    // Cleanup engines
    delete raw_engine;
    delete shared_engine;

    std::cout << "\n=== SUMMARY: Process " << process_id << " received "
              << received_count << " messages (expected 6) ===" << std::endl;
}

int main()
{
    std::cout << "========================================" << std::endl;
    std::cout << "   QEMU REAL MULTI-PROCESS TEST" << std::endl;
    std::cout << "   SharedMemoryEngine with 5 processes" << std::endl;
    std::cout << "========================================" << std::endl;

    // Cleanup any existing shared resources
    cleanup_shared_resources();

    // Create log directory if it doesn't exist
    system("mkdir -p logs/shared_mem");

    // Array to store child PIDs
    pid_t child_pids[5];

    // Fork 5 processes
    for (int i = 0; i < 5; ++i) {
        pid_t pid = fork();

        if (pid == 0) {
            // Child process
            if (i == 0) {
                // First child is the sender (process 1)
                sender_process();
            } else {
                // Other children are receivers (processes 2-5)
                receiver_process(i + 1);
            }
            exit(0);
        } else if (pid > 0) {
            // Parent process - store child PID
            child_pids[i] = pid;
            std::cout << "Started process " << (i + 1) << " with PID " << pid << std::endl;
        } else {
            perror("fork failed");
            // Kill already started processes
            for (int j = 0; j < i; ++j) {
                kill(child_pids[j], SIGTERM);
            }
            cleanup_shared_resources();
            return 1;
        }

        // Small delay between forks
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    std::cout << "All 5 processes started. Waiting for completion..." << std::endl;

    // Wait for all child processes to complete
    for (int i = 0; i < 5; ++i) {
        int status;
        waitpid(child_pids[i], &status, 0);
        std::cout << "Process " << (i + 1) << " (PID " << child_pids[i] << ") completed." << std::endl;
    }

    std::cout << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "          TEST COMPLETED" << std::endl;
    std::cout << "Check logs in logs/shared_mem/ directory" << std::endl;
    std::cout << "========================================" << std::endl;

    // Cleanup shared resources
    cleanup_shared_resources();

    return 0;
}