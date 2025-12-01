/**
 * test_ipc.cpp - Unit test for ComponentIPCChannel
 *
 * Tests inter-process communication using System V IPC (shmget/semget).
 * Does NOT require QEMU - runs as standalone test on host system.
 *
 * Test strategy:
 * 1. Parent process initializes IPC
 * 2. Fork child process
 * 3. Child attaches to IPC
 * 4. Parent writes messages to ring
 * 5. Child reads and validates messages
 * 6. Child writes response
 * 7. Parent reads and validates response
 */

#include <iostream>
#include <cstring>
#include <unistd.h>
#include <sys/wait.h>
#include "../includes/component_ipc_channel.h"

// ANSI color codes for output
#define COLOR_GREEN "\033[1;32m"
#define COLOR_RED "\033[1;31m"
#define COLOR_YELLOW "\033[1;33m"
#define COLOR_RESET "\033[0m"

#define TEST_ASSERT(condition, message) \
    do { \
        if (!(condition)) { \
            std::cerr << COLOR_RED << "[FAIL] " << message << COLOR_RESET << std::endl; \
            return false; \
        } else { \
            std::cout << COLOR_GREEN << "[PASS] " << message << COLOR_RESET << std::endl; \
        } \
    } while(0)

/**
 * Child process function - attaches to IPC and tests read/write
 */
bool child_process()
{
    std::cout << COLOR_YELLOW << "[CHILD] Starting child process (PID " << getpid() << ")" << COLOR_RESET << std::endl;

    // Give parent time to initialize
    sleep(1);

    // Attach to existing IPC
    std::cout << "[CHILD] Attaching to IPC..." << std::endl;
    try {
        ComponentIPCChannel::attach();
        std::cout << COLOR_GREEN << "[CHILD] Successfully attached to IPC" << COLOR_RESET << std::endl;
    } catch (const std::exception& e) {
        std::cerr << COLOR_RED << "[CHILD] Failed to attach: " << e.what() << COLOR_RESET << std::endl;
        return false;
    }

    // Test 1: Read message from parent
    std::cout << "[CHILD] Waiting for message from parent..." << std::endl;
    uint16_t src_port, dst_port;
    uint8_t buffer[ComponentIPCChannel::MTU];

    int bytes = ComponentIPCChannel::read(&src_port, &dst_port, buffer, ComponentIPCChannel::MTU);
    TEST_ASSERT(bytes > 0, "Child received message from parent");
    TEST_ASSERT(src_port == 100, "Source port is 100 (parent)");
    TEST_ASSERT(dst_port == 200, "Destination port is 200 (child)");

    std::string received_msg(reinterpret_cast<char*>(buffer), bytes);
    TEST_ASSERT(received_msg == "Hello from parent!", "Message content is correct");

    std::cout << COLOR_GREEN << "[CHILD] Received: \"" << received_msg << "\"" << COLOR_RESET << std::endl;

    // Test 2: Send response to parent
    std::cout << "[CHILD] Sending response to parent..." << std::endl;
    const char* response = "Hello from child!";
    int sent = ComponentIPCChannel::write(
        200,  // src_port (child)
        100,  // dst_port (parent)
        response,
        strlen(response)
    );
    TEST_ASSERT(sent > 0, "Child sent response to parent");

    std::cout << COLOR_GREEN << "[CHILD] All tests passed!" << COLOR_RESET << std::endl;
    return true;
}

/**
 * Parent process function - initializes IPC and tests write/read
 */
bool parent_process(pid_t child_pid)
{
    std::cout << COLOR_YELLOW << "[PARENT] Starting parent process (PID " << getpid() << ")" << COLOR_RESET << std::endl;

    // Initialize IPC
    std::cout << "[PARENT] Initializing IPC..." << std::endl;
    try {
        // Create /tmp/automotive_ipc for ftok
        std::system("touch /tmp/automotive_ipc");

        ComponentIPCChannel::initialize();
        std::cout << COLOR_GREEN << "[PARENT] Successfully initialized IPC" << COLOR_RESET << std::endl;
    } catch (const std::exception& e) {
        std::cerr << COLOR_RED << "[PARENT] Failed to initialize: " << e.what() << COLOR_RESET << std::endl;
        return false;
    }

    // Give child time to attach
    sleep(2);

    // Test 1: Send message to child
    std::cout << "[PARENT] Sending message to child..." << std::endl;
    const char* message = "Hello from parent!";
    int sent = ComponentIPCChannel::write(
        100,  // src_port (parent)
        200,  // dst_port (child)
        message,
        strlen(message)
    );
    TEST_ASSERT(sent > 0, "Parent sent message to child");

    // Test 2: Read response from child
    std::cout << "[PARENT] Waiting for response from child..." << std::endl;
    uint16_t src_port, dst_port;
    uint8_t buffer[ComponentIPCChannel::MTU];

    int bytes = ComponentIPCChannel::read(&src_port, &dst_port, buffer, ComponentIPCChannel::MTU);
    TEST_ASSERT(bytes > 0, "Parent received response from child");
    TEST_ASSERT(src_port == 200, "Source port is 200 (child)");
    TEST_ASSERT(dst_port == 100, "Destination port is 100 (parent)");

    std::string received_msg(reinterpret_cast<char*>(buffer), bytes);
    TEST_ASSERT(received_msg == "Hello from child!", "Response content is correct");

    std::cout << COLOR_GREEN << "[PARENT] Received: \"" << received_msg << "\"" << COLOR_RESET << std::endl;

    // Wait for child to finish
    int status;
    waitpid(child_pid, &status, 0);
    TEST_ASSERT(WIFEXITED(status) && WEXITSTATUS(status) == 0, "Child process exited successfully");

    // Cleanup
    std::cout << "[PARENT] Cleaning up IPC..." << std::endl;
    ComponentIPCChannel::cleanup();

    std::cout << COLOR_GREEN << "[PARENT] All tests passed!" << COLOR_RESET << std::endl;
    return true;
}

/**
 * Test broadcast functionality
 */
bool test_broadcast()
{
    std::cout << COLOR_YELLOW << "\n=== Test Broadcast ===" << COLOR_RESET << std::endl;

    // Create /tmp/automotive_ipc for ftok
    std::system("touch /tmp/automotive_ipc");

    // Initialize IPC
    ComponentIPCChannel::initialize();

    pid_t child1 = fork();
    if (child1 == 0) {
        // Child 1
        ComponentIPCChannel::attach();

        uint16_t src, dst;
        uint8_t buf[ComponentIPCChannel::MTU];

        // Read broadcast message
        int n = ComponentIPCChannel::read(&src, &dst, buf, ComponentIPCChannel::MTU);
        if (n > 0 && dst == 0xFF) {
            std::cout << COLOR_GREEN << "[CHILD1] Received broadcast!" << COLOR_RESET << std::endl;
            exit(0);
        } else {
            std::cout << COLOR_RED << "[CHILD1] Failed to receive broadcast" << COLOR_RESET << std::endl;
            exit(1);
        }
    }

    pid_t child2 = fork();
    if (child2 == 0) {
        // Child 2
        ComponentIPCChannel::attach();

        uint16_t src, dst;
        uint8_t buf[ComponentIPCChannel::MTU];

        // Read broadcast message
        int n = ComponentIPCChannel::read(&src, &dst, buf, ComponentIPCChannel::MTU);
        if (n > 0 && dst == 0xFF) {
            std::cout << COLOR_GREEN << "[CHILD2] Received broadcast!" << COLOR_RESET << std::endl;
            exit(0);
        } else {
            std::cout << COLOR_RED << "[CHILD2] Failed to receive broadcast" << COLOR_RESET << std::endl;
            exit(1);
        }
    }

    // Parent sends broadcast
    sleep(1);
    const char* msg = "Broadcast message";
    ComponentIPCChannel::write(0, 0xFF, msg, strlen(msg));
    std::cout << "[PARENT] Sent broadcast message" << std::endl;

    // Wait for both children
    int status1, status2;
    waitpid(child1, &status1, 0);
    waitpid(child2, &status2, 0);

    ComponentIPCChannel::cleanup();

    bool success = (WIFEXITED(status1) && WEXITSTATUS(status1) == 0 &&
                    WIFEXITED(status2) && WEXITSTATUS(status2) == 0);

    if (success) {
        std::cout << COLOR_GREEN << "Broadcast test passed!" << COLOR_RESET << std::endl;
    } else {
        std::cout << COLOR_RED << "Broadcast test failed!" << COLOR_RESET << std::endl;
    }

    return success;
}

int main()
{
    std::cout << COLOR_YELLOW << "========================================" << COLOR_RESET << std::endl;
    std::cout << COLOR_YELLOW << "  ComponentIPCChannel Unit Test" << COLOR_RESET << std::endl;
    std::cout << COLOR_YELLOW << "========================================" << COLOR_RESET << std::endl;

    std::cout << COLOR_YELLOW << "\n=== Test Basic IPC ===" << COLOR_RESET << std::endl;

    // Fork child process
    pid_t pid = fork();

    if (pid < 0) {
        std::cerr << COLOR_RED << "Fork failed!" << COLOR_RESET << std::endl;
        return 1;
    }

    bool success;

    if (pid == 0) {
        // Child process
        success = child_process();
        return success ? 0 : 1;
    } else {
        // Parent process
        success = parent_process(pid);

        if (!success) {
            std::cerr << COLOR_RED << "\n=== TESTS FAILED ===" << COLOR_RESET << std::endl;
            return 1;
        }
    }

    // Run broadcast test
    if (!test_broadcast()) {
        std::cerr << COLOR_RED << "\n=== BROADCAST TEST FAILED ===" << COLOR_RESET << std::endl;
        return 1;
    }

    std::cout << COLOR_GREEN << "\n========================================" << COLOR_RESET << std::endl;
    std::cout << COLOR_GREEN << "  ALL TESTS PASSED!" << COLOR_RESET << std::endl;
    std::cout << COLOR_GREEN << "========================================" << COLOR_RESET << std::endl;

    return 0;
}
