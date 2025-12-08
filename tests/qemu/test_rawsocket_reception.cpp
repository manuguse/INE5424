/**
 * Unit test for RawSocketEngine reception
 * Tests both sending and receiving via raw sockets in QEMU
 *
 * ENHANCED VERSION with detailed diagnostics
 */
#include <iostream>
#include <cstring>
#include <thread>
#include <chrono>
#include <atomic>
#include <unistd.h>
#include <sys/socket.h>
#include <linux/if_packet.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <poll.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <ifaddrs.h>

struct TestFrame {
    uint8_t dst[6];
    uint8_t src[6];
    uint16_t ethertype;
    uint8_t payload[64];
} __attribute__((packed));

static std::atomic<int> received_count{0};
static std::atomic<int> poll_events{0};
static std::atomic<int> all_frames_received{0};
static std::atomic<bool> running{true};

std::string mac_to_str(const uint8_t* mac) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return buf;
}

int find_interface(std::string& name, int& index, uint8_t* mac) {
    struct ifaddrs* ifaddrs_ptr;
    if (getifaddrs(&ifaddrs_ptr) == -1) {
        perror("getifaddrs");
        return -1;
    }

    for (struct ifaddrs* ifa = ifaddrs_ptr; ifa != nullptr; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr == nullptr) continue;
        if (ifa->ifa_flags & IFF_LOOPBACK) continue;
        if (!(ifa->ifa_flags & IFF_UP) || !(ifa->ifa_flags & IFF_RUNNING)) continue;
        if (ifa->ifa_addr->sa_family != AF_PACKET) continue;

        name = ifa->ifa_name;
        freeifaddrs(ifaddrs_ptr);

        index = if_nametoindex(name.c_str());
        if (index == 0) {
            perror("if_nametoindex");
            return -1;
        }

        int sock = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
        if (sock < 0) {
            perror("socket for MAC");
            return -1;
        }
        struct ifreq ifr = {};
        strncpy(ifr.ifr_name, name.c_str(), IFNAMSIZ - 1);
        if (ioctl(sock, SIOCGIFHWADDR, &ifr) == -1) {
            perror("ioctl SIOCGIFHWADDR");
            close(sock);
            return -1;
        }
        memcpy(mac, ifr.ifr_hwaddr.sa_data, 6);
        close(sock);

        return 0;
    }

    freeifaddrs(ifaddrs_ptr);
    return -1;
}

void receiver_thread_poll(int fd, const uint8_t* my_mac) {
    std::cout << "[RX] Receiver thread started (poll mode)" << std::endl;

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;

    int timeout_count = 0;
    int error_count = 0;

    while (running.load()) {
        int ret = poll(&pfd, 1, 100); // 100ms timeout

        if (!running.load()) break;

        if (ret < 0) {
            if (errno == EINTR) continue;
            perror("[RX] poll failed");
            error_count++;
            if (error_count > 10) break;
            continue;
        }

        if (ret == 0) {
            timeout_count++;
            continue;
        }

        poll_events.fetch_add(1);

        if (pfd.revents & POLLIN) {
            // Read ALL available frames
            while (true) {
                uint8_t buffer[2048];
                struct sockaddr_ll from;
                socklen_t from_len = sizeof(from);

                ssize_t bytes = recvfrom(fd, buffer, sizeof(buffer), MSG_DONTWAIT,
                                         (struct sockaddr*)&from, &from_len);

                if (bytes < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    perror("[RX] recvfrom failed");
                    break;
                }

                if (bytes < 14) continue; // Too small for Ethernet header

                all_frames_received.fetch_add(1);

                // Parse Ethernet header
                uint8_t* dst = buffer;
                uint8_t* src = buffer + 6;
                uint16_t ethertype = ntohs(*(uint16_t*)(buffer + 12));

                // Check if it's for us (broadcast or our MAC)
                static const uint8_t broadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
                bool is_broadcast = memcmp(dst, broadcast, 6) == 0;
                bool is_for_me = memcmp(dst, my_mac, 6) == 0;
                bool is_from_me = memcmp(src, my_mac, 6) == 0;

                // Log ALL frames for debugging
                std::cout << "[RX] Frame #" << all_frames_received.load()
                          << " bytes=" << bytes
                          << " ethertype=0x" << std::hex << ethertype << std::dec
                          << " from=" << mac_to_str(src)
                          << " to=" << mac_to_str(dst)
                          << (is_from_me ? " [LOOPBACK]" : " [EXTERNAL]")
                          << std::endl;

                // Count our test frames (ethertype 0x88B5) from other VMs
                if (ethertype == 0x88B5 && !is_from_me && (is_broadcast || is_for_me)) {
                    received_count.fetch_add(1);
                    std::cout << "[RX] *** TEST FRAME from other VM! Count=" << received_count.load() << std::endl;
                }
            }
        }

        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            std::cout << "[RX] Socket error/hangup" << std::endl;
            break;
        }
    }

    std::cout << "[RX] Thread stopped. Timeouts=" << timeout_count
              << " poll_events=" << poll_events.load()
              << " all_frames=" << all_frames_received.load() << std::endl;
}

int main() {
    std::cout << "========================================" << std::endl;
    std::cout << "   RawSocket Reception Test v2" << std::endl;
    std::cout << "========================================" << std::endl;

    const char* vm_id_str = std::getenv("VM_ID");
    int vm_id = vm_id_str ? std::atoi(vm_id_str) : 0;
    std::cout << "VM_ID: " << vm_id << std::endl;

    std::string iface_name;
    int iface_index;
    uint8_t my_mac[6];

    if (find_interface(iface_name, iface_index, my_mac) != 0) {
        std::cerr << "Failed to find network interface" << std::endl;
        return 1;
    }

    std::cout << "Interface: " << iface_name << " (index=" << iface_index << ")" << std::endl;
    std::cout << "MAC: " << mac_to_str(my_mac) << std::endl;

    // Create raw socket - use SOCK_DGRAM instead of SOCK_RAW for testing
    int sock_fd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    if (sock_fd < 0) {
        perror("socket");
        return 1;
    }

    // Bind to interface
    struct sockaddr_ll sll = {};
    sll.sll_family = AF_PACKET;
    sll.sll_protocol = htons(ETH_P_ALL);
    sll.sll_ifindex = iface_index;

    if (bind(sock_fd, (struct sockaddr*)&sll, sizeof(sll)) < 0) {
        perror("bind");
        close(sock_fd);
        return 1;
    }

    // Set non-blocking
    int flags = fcntl(sock_fd, F_GETFL, 0);
    fcntl(sock_fd, F_SETFL, flags | O_NONBLOCK);

    std::cout << "Raw socket created fd=" << sock_fd << std::endl;

    // Start receiver thread
    std::thread rx_thread(receiver_thread_poll, sock_fd, my_mac);

    // Wait for receiver to be ready and for other VMs to start
    std::cout << "\n--- Waiting 3s for other VMs to start ---" << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(3));

    // Send test frames
    std::cout << "\n--- Sending 10 test frames ---" << std::endl;

    for (int i = 0; i < 10; i++) {
        TestFrame frame = {};

        // Broadcast destination
        memset(frame.dst, 0xFF, 6);
        // Our MAC as source
        memcpy(frame.src, my_mac, 6);
        // Test ethertype
        frame.ethertype = htons(0x88B5);
        // Payload with test data
        snprintf((char*)frame.payload, sizeof(frame.payload), "VM%d Frame %d", vm_id, i);

        // Send
        struct sockaddr_ll dest = {};
        dest.sll_family = AF_PACKET;
        dest.sll_protocol = htons(0x88B5);
        dest.sll_ifindex = iface_index;
        dest.sll_halen = ETH_ALEN;
        memcpy(dest.sll_addr, frame.dst, 6);

        ssize_t sent = sendto(sock_fd, &frame, sizeof(frame), 0,
                              (struct sockaddr*)&dest, sizeof(dest));

        if (sent < 0) {
            perror("[TX] sendto failed");
        } else {
            std::cout << "[TX] Sent frame " << i << " (" << sent << " bytes)" << std::endl;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }

    // Wait for more frames
    std::cout << "\n--- Waiting 5s for frames from other VMs ---" << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(5));

    // Stop receiver
    running.store(false);
    rx_thread.join();

    // Report results
    std::cout << "\n========================================" << std::endl;
    std::cout << "   TEST RESULTS" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "Frames sent: 10" << std::endl;
    std::cout << "All frames received: " << all_frames_received.load() << std::endl;
    std::cout << "Test frames from other VMs: " << received_count.load() << std::endl;
    std::cout << "Poll events: " << poll_events.load() << std::endl;

    if (all_frames_received.load() > 0) {
        std::cout << "STATUS: Raw socket IS receiving frames" << std::endl;
        if (received_count.load() > 0) {
            std::cout << "STATUS: PASS - Inter-VM communication works!" << std::endl;
        } else {
            std::cout << "STATUS: PARTIAL - Only seeing local frames (loopback)" << std::endl;
            std::cout << "  -> QEMU multicast may not be working correctly" << std::endl;
        }
    } else {
        std::cout << "STATUS: FAIL - No frames received at all" << std::endl;
        std::cout << "  -> Raw socket or poll() issue" << std::endl;
    }

    close(sock_fd);

    std::cout << "\n=== TEST COMPLETED ===" << std::endl;
    return received_count.load() > 0 ? 0 : 1;
}
