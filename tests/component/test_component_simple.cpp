#include <iostream>
#include <chrono>
#include <thread>
#include "../../includes/component.h"
#include "../../includes/shared_memory_engine.h"
#include "../../includes/nic.h"
#include "../../includes/protocol.h"
#include "../../includes/engines.h"

using TestNIC = NIC<MockRawEngine, SharedMemoryEngine>;
using TestProtocol = Protocol<TestNIC>;
using TestComponent = Component<TestProtocol>;

int main()
{
    std::cout << "Simple Component Test" << std::endl;

    // Create engines
    TestNIC::Address mac;
    mac.bytes = {0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x01};

    MockRawEngine raw_engine(mac);
    SharedMemoryEngine shared_engine(mac);

    std::cout << "Created engines" << std::endl;

    // Create NIC
    TestNIC nic(raw_engine, shared_engine);

    std::cout << "Created NIC" << std::endl;

    if (!nic.open_impl()) {
        std::cout << "Failed to open NIC" << std::endl;
        return 1;
    }

    std::cout << "Opened NIC" << std::endl;

    // Create Protocol
    TestProtocol protocol(&nic);

    std::cout << "Created Protocol" << std::endl;

    // Create address
    TestProtocol::Address addr(mac);

    std::cout << "About to create Component..." << std::endl;
    std::cout.flush();

    // Create Component - this might block if threads are blocking
    {
        TestComponent component(&protocol, addr, 1001);

        std::cout << "Created Component!" << std::endl;

        // Sleep a bit to let threads run
        std::this_thread::sleep_for(std::chrono::seconds(2));

        std::cout << "Test completed successfully" << std::endl;
    }

    nic.close_impl();

    return 0;
}
