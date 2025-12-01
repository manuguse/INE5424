#include <iostream>
#include <chrono>
#include <thread>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../../includes/shared_memory_engine.h"
#include "../../includes/nic.h"
#include "../../includes/protocol.h"
#include "../../includes/communicator.h"
#include "../../includes/engines.h"

// Type aliases for testing
using TestNIC = NIC<MockRawEngine, SharedMemoryEngine>;
using TestProtocol = Protocol<TestNIC>;
using TestCommunicator = Communicator<TestProtocol>;

void cleanup_shared_resources()
{
    // Cleanup shared memory and semaphores
    shm_unlink("/automotive_vm_shm");
    sem_unlink("/automotive_vm_sem");
}

void parent_process()
{
    std::cout << "=== PARENT PROCESS (Navigation Component) ===\n";

    // Setup Navigation component (port 1, MAC ending in 01)
    TestNIC::Address nav_mac;
    nav_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x01};
    TestProtocol::Address nav_addr(nav_mac);

    if (!TestNIC::open()) {
        std::cout << "❌ Failed to open NIC\n";
        return;
    }

    TestCommunicator navigation(&TestProtocol::instance(), nav_addr);
    std::cout << "✅ Navigation component ready (MAC: AA:BB:CC:DD:00:01, port: " << nav_addr.port << ")\n";

    // Give child process time to start
    std::this_thread::sleep_for(std::chrono::seconds(2));

    // Send messages to Entertainment component
    TestNIC::Address ent_mac;
    ent_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x02};
    TestProtocol::Address ent_addr(ent_mac);

    std::cout << "\n--- SENDING MESSAGES TO ENTERTAINMENT ---\n";

    for (int i = 0; i < 5; ++i) {
        std::string msg = "Navigation update " + std::to_string(i);
        Message nav_msg(100 + i, msg.c_str(), msg.size());

        if (navigation.send_to(ent_addr, &nav_msg)) {
            std::cout << "✅ Sent: " << msg << "\n";
        } else {
            std::cout << "❌ Failed to send: " << msg << "\n";
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    // Wait for child to finish processing
    std::this_thread::sleep_for(std::chrono::seconds(2));

    TestNIC::close();
    std::cout << "🏁 Parent process finished\n";
}

void child_process()
{
    std::cout << "=== CHILD PROCESS (Entertainment Component) ===\n";

    // Give parent time to initialize first
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // Setup Entertainment component (port 2, MAC ending in 02)
    TestNIC::Address ent_mac;
    ent_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x02};
    TestProtocol::Address ent_addr(ent_mac);

    if (!TestNIC::open()) {
        std::cout << "❌ Child failed to open NIC\n";
        return;
    }

    TestCommunicator entertainment(&TestProtocol::instance(), ent_addr);
    std::cout << "✅ Entertainment component ready (MAC: AA:BB:CC:DD:00:02, port: " << ent_addr.port << ")\n";

    std::cout << "\n--- WAITING FOR MESSAGES ---\n";

    // Receive messages for 10 seconds
    auto start_time = std::chrono::steady_clock::now();
    int received_count = 0;

    while (std::chrono::steady_clock::now() - start_time < std::chrono::seconds(10)) {
        Message msg;
        if (entertainment.receive(&msg)) {
            received_count++;
            std::cout << "✅ Received message " << received_count
                      << " (origin: " << msg.origin << "): ";

            // Print payload
            for (int i = 0; i < msg.size && i < 50; ++i) {
                std::cout << static_cast<char>(msg.payload[i]);
            }
            std::cout << "\n";
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    TestNIC::close();
    std::cout << "🏁 Child process finished (received " << received_count << " messages)\n";
}

int main()
{
    std::cout << "========================================\n";
    std::cout << "   SHARED MEMORY ENGINE MULTI-PROCESS TEST\n";
    std::cout << "========================================\n";

    // Cleanup any existing shared resources
    cleanup_shared_resources();

    pid_t pid = fork();

    if (pid == 0) {
        // Child process
        child_process();
        exit(0);
    } else if (pid > 0) {
        // Parent process
        parent_process();

        // Wait for child to finish
        int status;
        waitpid(pid, &status, 0);

        std::cout << "\n========================================\n";
        std::cout << "           TEST COMPLETED\n";
        std::cout << "========================================\n";

        // Cleanup shared resources
        cleanup_shared_resources();
    } else {
        perror("fork failed");
        cleanup_shared_resources();
        return 1;
    }

    return 0;
}