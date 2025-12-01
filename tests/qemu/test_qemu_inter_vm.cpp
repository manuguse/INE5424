#include <iostream>
#include <iomanip>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <fstream>
#include <chrono>
#include <thread>
#include "../../includes/raw_socket_engine.h"
#include "../../includes/nic.h"
#include "../../includes/protocol.h"
#include "../../includes/communicator.h"
#include "../../includes/shared_memory_engine.h"

// Type aliases for the inter-VM test
using TestNIC = NIC<RawSocketEngine, SharedMemoryEngine>;
using TestProtocol = Protocol<TestNIC>;
using TestCommunicator = Communicator<TestProtocol>;

const int VM_COUNT = 5;

// Function to create engines for each VM process
std::pair<RawSocketEngine*, SharedMemoryEngine*> create_engines_for_vm(int vm_id)
{
    // Configure MAC address for this VM
    TestNIC::Address vm_mac;
    vm_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, static_cast<uint8_t>(0x10 + vm_id)};

    RawSocketEngine* raw_engine = new RawSocketEngine(vm_mac);
    SharedMemoryEngine* shared_engine = new SharedMemoryEngine(vm_mac);

    return std::make_pair(raw_engine, shared_engine);
}

// Sender VM process (VM 1) - runs inside QEMU
void sender_vm_process()
{
    int vm_id = 1;
    std::cout << "=== SENDER VM " << vm_id << " STARTED (INSIDE QEMU) ===" << std::endl;
    std::cout << "PID: " << getpid() << " UID: " << getuid() << std::endl;

    auto engines = create_engines_for_vm(vm_id);
    RawSocketEngine* raw_engine = engines.first;
    SharedMemoryEngine* shared_engine = engines.second;

    TestNIC nic(*raw_engine, *shared_engine);

    std::cout << "Opening NIC for VM " << vm_id << "..." << std::endl;
    if (!nic.open_impl()) {
        std::cout << "ERROR: Failed to open NIC for VM " << vm_id << std::endl;
        delete raw_engine;
        delete shared_engine;
        return;
    }

    TestProtocol protocol(&nic);
    TestNIC::Address sender_mac;
    sender_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, 0x11};
    TestProtocol::Address sender_addr(sender_mac);
    TestCommunicator sender(&protocol, sender_addr);

    std::cout << "✅ VM1 ready with raw sockets! MAC: 52:54:00:12:34:11" << std::endl;

    // Simple delay to let all VMs boot and initialize
    std::cout << "Waiting 5 seconds for all VMs to initialize..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(5));

    std::cout << "\n=== STARTING INTER-VM RAW SOCKET TRANSMISSION ===" << std::endl;

    // First, send broadcast message
    std::cout << "\n🔊 Sending BROADCAST message to all VMs" << std::endl;
    std::string broadcast_content = "BROADCAST from VM1 to ALL VMs";
    Message broadcast_msg(1000, broadcast_content.c_str(), broadcast_content.size());

    if (sender.send(&broadcast_msg)) {
        std::cout << "  ✅ BROADCAST SENT: '" << broadcast_content << "'" << std::endl;
    } else {
        std::cout << "  ❌ FAILED to send broadcast" << std::endl;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // Then send unicast messages to each receiver VM (2-5)
    for (int receiver_vm = 2; receiver_vm <= VM_COUNT; ++receiver_vm) {
        TestNIC::Address receiver_mac;
        receiver_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, static_cast<uint8_t>(0x10 + receiver_vm)};
        TestProtocol::Address receiver_addr(receiver_mac);

        std::cout << "\nSending unicast to VM" << receiver_vm << " (MAC: 52:54:00:12:34:1" << receiver_vm << ")" << std::endl;

        for (int msg_num = 1; msg_num <= 3; ++msg_num) {
            std::string msg_content = "Raw socket msg " + std::to_string(msg_num) +
                                      " from VM1 to VM" + std::to_string(receiver_vm);
            Message msg(1000 + receiver_vm * 10 + msg_num, msg_content.c_str(), msg_content.size());

            if (sender.send_to(receiver_addr, &msg)) {
                std::cout << "  ✅ SENT: '" << msg_content << "'" << std::endl;
            } else {
                std::cout << "  ❌ FAILED to send message " << msg_num
                          << " to VM" << receiver_vm << std::endl;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    }

    std::cout << "\nWaiting 3 seconds for receivers to process..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(3));

    nic.close_impl();
    delete raw_engine;
    delete shared_engine;

    std::cout << "\n=== SENDER VM 1 COMPLETED ===" << std::endl;
}

// Receiver VM process (VMs 2-5) - runs inside QEMU
void receiver_vm_process(int vm_id)
{
    std::cout << "=== RECEIVER VM " << vm_id << " STARTED (INSIDE QEMU) ===" << std::endl;
    std::cout << "PID: " << getpid() << " UID: " << getuid() << std::endl;

    auto engines = create_engines_for_vm(vm_id);
    RawSocketEngine* raw_engine = engines.first;
    SharedMemoryEngine* shared_engine = engines.second;

    TestNIC nic(*raw_engine, *shared_engine);

    std::cout << "Opening NIC for VM " << vm_id << "..." << std::endl;
    if (!nic.open_impl()) {
        std::cout << "ERROR: Failed to open NIC for VM " << vm_id << std::endl;
        delete raw_engine;
        delete shared_engine;
        return;
    }

    TestProtocol protocol(&nic);
    TestNIC::Address receiver_mac;
    receiver_mac.bytes = {0x52, 0x54, 0x00, 0x12, 0x34, static_cast<uint8_t>(0x10 + vm_id)};
    TestProtocol::Address receiver_addr(receiver_mac);
    TestCommunicator receiver(&protocol, receiver_addr);

    std::cout << "✅ VM" << vm_id << " ready with raw sockets! MAC: 52:54:00:12:34:1" << vm_id << std::endl;

    int messages_received = 0;
    std::cout << "VM" << vm_id << " listening for inter-VM messages (15 seconds)..." << std::endl;

    // Listen for messages (blocking receive in loop with timeout)
    auto start_time = std::chrono::steady_clock::now();
    while (true) {
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - start_time).count();
        if (elapsed >= 15) break;

        Message msg;
        if (receiver.receive(&msg)) {
            messages_received++;
            std::cout << "  📨 RECEIVED [" << messages_received << "]: origin=" << msg.origin
                      << " size=" << msg.size
                      << " data='" << std::string((char*)msg.payload, msg.size) << "'" << std::endl;
        }
    }

    std::cout << "\nVM" << vm_id << " Summary: Received " << messages_received << " messages" << std::endl;

    nic.close_impl();
    delete raw_engine;
    delete shared_engine;

    std::cout << "=== RECEIVER VM " << vm_id << " COMPLETED ===" << std::endl;
}

int main(int argc, char* argv[])
{
    std::cout << "=========================================" << std::endl;
    std::cout << "   QEMU INTER-VM RAW SOCKET TEST" << std::endl;
    std::cout << "   Single process per QEMU instance" << std::endl;
    std::cout << "=========================================" << std::endl;

    // Get VM ID from environment variable
    const char* vm_id_str = getenv("VM_ID");
    if (!vm_id_str) {
        std::cerr << "ERROR: VM_ID environment variable not set" << std::endl;
        return 1;
    }

    int vm_id = atoi(vm_id_str);
    std::cout << "Running as VM " << vm_id << " with raw socket privileges" << std::endl;

    if (vm_id == 1) {
        sender_vm_process();
    } else if (vm_id >= 2 && vm_id <= VM_COUNT) {
        receiver_vm_process(vm_id);
    } else {
        std::cerr << "ERROR: Invalid VM_ID " << vm_id << std::endl;
        return 1;
    }

    return 0;
}
