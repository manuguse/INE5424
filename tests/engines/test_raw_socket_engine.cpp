#include <iostream>
#include <chrono>
#include <thread>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include "../../includes/raw_socket_engine.h"
#include "../../includes/nic.h"
#include "../../includes/protocol.h"
#include "../../includes/shared_memory_engine.h"

// Type aliases for testing
using TestNIC = NIC<RawSocketEngine, SharedMemoryEngine>;
using TestProtocol = Protocol<TestNIC>;

void test_raw_socket_basic()
{
    std::cout << "=== TESTING RawSocketEngine Basic Operations ===" << std::endl;

    // Configure MAC for this test
    Ethernet::Address test_mac;
    test_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x01, 0x01};

    RawSocketEngine engine(test_mac);

    // Test open/close
    std::cout << "Testing open()..." << std::endl;
    if (engine.open()) {
        std::cout << "✅ RawSocketEngine opened successfully" << std::endl;

        // Show interface info
        std::cout << "Interface: " << engine.get_interface_name() << std::endl;
        std::cout << "Network MAC: " << std::hex;
        auto net_mac = engine.get_network_mac();
        for (int i = 0; i < 6; ++i) {
            std::cout << static_cast<int>(net_mac.bytes[i]);
            if (i < 5) std::cout << ":";
        }
        std::cout << std::dec << std::endl;

        engine.dump_stats();

        std::cout << "Testing close()..." << std::endl;
        engine.close();
        std::cout << "✅ RawSocketEngine closed successfully" << std::endl;
    } else {
        std::cout << "❌ Failed to open RawSocketEngine" << std::endl;
        std::cout << "Note: This test requires root privileges or CAP_NET_RAW capability" << std::endl;
    }
}

void test_callback_mechanism()
{
    std::cout << "\n=== TESTING RawSocketEngine Callback Mechanism ===" << std::endl;

    Ethernet::Address test_mac;
    test_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x02, 0x01};

    RawSocketEngine engine(test_mac);

    bool callback_called = false;
    Ethernet::Frame received_frame;

    // Set callback
    engine.set_rx_callback([&](const Ethernet::Frame& frame) {
        std::cout << "[CALLBACK] Frame received!" << std::endl;
        std::cout << "  Dst: " << std::hex;
        for (int i = 0; i < 6; ++i) {
            std::cout << static_cast<int>(frame.dst[i]);
            if (i < 5) std::cout << ":";
        }
        std::cout << std::dec << std::endl;
        callback_called = true;
        received_frame = frame;
    });

    if (engine.open()) {
        std::cout << "✅ Callback mechanism ready" << std::endl;
        std::cout << "Listening for 5 seconds..." << std::endl;

        // Listen for frames
        std::this_thread::sleep_for(std::chrono::seconds(5));

        if (callback_called) {
            std::cout << "✅ Callback was triggered" << std::endl;
        } else {
            std::cout << "ℹ️  No frames received (normal if no network traffic)" << std::endl;
        }

        engine.close();
    } else {
        std::cout << "❌ Failed to open engine for callback test" << std::endl;
    }
}

void test_inter_vm_communication()
{
    std::cout << "\n=== TESTING Inter-VM Communication ===" << std::endl;

    // Create two different VM MACs for testing
    Ethernet::Address vm1_mac, vm2_mac;
    vm1_mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x01, 0x01};  // VM1
    vm2_mac.bytes = {0xAA, 0xBB, 0xCC, 0xEE, 0x02, 0x01};  // VM2 (different)

    std::cout << "VM1 MAC: AA:BB:CC:DD:01:01" << std::endl;
    std::cout << "VM2 MAC: AA:BB:CC:EE:02:01" << std::endl;

    pid_t child_pid = fork();

    if (child_pid == 0) {
        // Child process - VM2 receiver
        std::cout << "[VM2] Starting receiver..." << std::endl;

        RawSocketEngine engine(vm2_mac);
        bool frame_received = false;

        engine.set_rx_callback([&](const Ethernet::Frame& frame) {
            std::cout << "[VM2] Inter-VM frame received!" << std::endl;
            frame_received = true;
        });

        if (engine.open()) {
            std::cout << "[VM2] Listening for 10 seconds..." << std::endl;

            auto start_time = std::chrono::steady_clock::now();
            while (std::chrono::steady_clock::now() - start_time < std::chrono::seconds(10)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                if (frame_received) break;
            }

            if (frame_received) {
                std::cout << "[VM2] ✅ Successfully received inter-VM frame" << std::endl;
            } else {
                std::cout << "[VM2] ℹ️  No inter-VM frames received" << std::endl;
            }

            engine.close();
        }

        exit(0);

    } else if (child_pid > 0) {
        // Parent process - VM1 sender
        std::this_thread::sleep_for(std::chrono::seconds(2)); // Let receiver start

        std::cout << "[VM1] Starting sender..." << std::endl;

        RawSocketEngine engine(vm1_mac);

        if (engine.open()) {
            // Create test frame for inter-VM communication
            Ethernet::Frame test_frame;
            Ethernet::to_bytes(vm2_mac, test_frame.dst);  // Send to VM2
            Ethernet::to_bytes(vm1_mac, test_frame.src);  // From VM1
            test_frame.ethertype = Ethernet::PROTOCOL_TEST;

            std::string test_payload = "Hello from VM1 to VM2";
            test_frame.set_payload(test_payload.c_str(), test_payload.size());

            std::cout << "[VM1] Sending inter-VM frame..." << std::endl;

            int result = engine.send(test_frame);
            if (result > 0) {
                std::cout << "[VM1] ✅ Frame sent successfully" << std::endl;
            } else {
                std::cout << "[VM1] ❌ Failed to send frame" << std::endl;
            }

            engine.close();
        }

        // Wait for child
        int status;
        waitpid(child_pid, &status, 0);

    } else {
        perror("fork failed");
    }
}

int main()
{
    std::cout << "=========================================" << std::endl;
    std::cout << "   RAW SOCKET ENGINE COMPREHENSIVE TEST" << std::endl;
    std::cout << "=========================================" << std::endl;

    if (getuid() != 0) {
        std::cout << "⚠️  WARNING: Not running as root. Some tests may fail." << std::endl;
        std::cout << "   For full testing, run with: sudo ./test_raw_socket_engine" << std::endl;
        std::cout << std::endl;
    }

    test_raw_socket_basic();
    test_callback_mechanism();
    test_inter_vm_communication();

    std::cout << "\n=========================================" << std::endl;
    std::cout << "   RAW SOCKET ENGINE TESTS COMPLETED" << std::endl;
    std::cout << "=========================================" << std::endl;

    return 0;
}