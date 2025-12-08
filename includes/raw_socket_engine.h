#pragma once

#include <functional>
#include <thread>
#include <atomic>
#include <string>
#include <sys/socket.h>
#include <linux/if_packet.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <sys/signalfd.h>
#include <signal.h>
#include <fcntl.h>
#include <cstring>
#include <unistd.h>
#include <ifaddrs.h>
#include <sys/ioctl.h>
#include <linux/sockios.h>
#include <arpa/inet.h>

#include "ethernet.h"
#include "debug.h"

/**
 * Real raw socket engine for inter-VM communication
 * Uses SIGIO for asynchronous frame reception
 */
class RawSocketEngine
{
public:
    using Frame = Ethernet::Frame;
    using RxCallback = std::function<void(const Frame&)>;

    explicit RawSocketEngine(const Ethernet::Address& configured_mac);
    ~RawSocketEngine();

    // Delete copy/move
    RawSocketEngine(const RawSocketEngine&) = delete;
    RawSocketEngine& operator=(const RawSocketEngine&) = delete;
    RawSocketEngine(RawSocketEngine&&) = delete;
    RawSocketEngine& operator=(RawSocketEngine&&) = delete;

    // Public interface
    bool open();
    void close();
    void set_rx_callback(RxCallback cb);
    int send(const Frame& frame);

    // Accessors
    const std::string& get_interface_name() const;
    Ethernet::Address get_network_mac() const;
    void dump_stats() const;

private:
    // Raw socket management
    bool create_raw_socket();
    bool bind_to_interface();
    void cleanup_socket();

    // SIGIO-based async I/O
    bool setup_sigio();
    void sigio_monitor_thread();
    void start_sigio_thread();
    void stop_sigio_thread();

    // Frame processing
    bool receive_frame();
    bool is_frame_for_me(const Frame& frame) const;
    bool send_raw_frame(const Frame& frame);

    // Network interface management
    bool find_network_interface();
    bool get_interface_index();
    bool get_interface_mac();

    // Utility
    static std::string mac_to_str(const Ethernet::Address& a);

private:
    // Socket state
    int _raw_socket_fd;
    bool _open;
    pid_t _my_pid;

    // Network interface
    std::string _interface_name;
    int _interface_index;
    Ethernet::Address _interface_mac;  // Real MAC from network interface
    Ethernet::Address _configured_mac; // MAC configured for this engine

    // SIGIO-based async I/O
    int _signal_fd;
    std::thread _sigio_thread;
    std::atomic<bool> _sigio_running;
    RxCallback _rx_callback;

    // Statistics
    std::atomic<uint64_t> _frames_sent;
    std::atomic<uint64_t> _frames_received;
    std::atomic<uint64_t> _frames_dropped;
};

// ============================================================================
// Constructor & Destructor
// ============================================================================

inline RawSocketEngine::RawSocketEngine(const Ethernet::Address& configured_mac)
    : _raw_socket_fd(-1)
    , _open(false)
    , _my_pid(getpid())
    , _interface_index(-1)
    , _configured_mac(configured_mac)
    , _signal_fd(-1)
    , _sigio_running(false)
    , _frames_sent(0)
    , _frames_received(0)
    , _frames_dropped(0)
{
    Debug::log("[RawSocketEngine] Constructor with configured MAC: ", mac_to_str(configured_mac),
               " (PID=", _my_pid, ")");
}

inline RawSocketEngine::~RawSocketEngine()
{
    if (_open) {
        close();
    }
}

// ============================================================================
// Public Interface Methods
// ============================================================================

inline bool RawSocketEngine::open()
{
    if (_open) {
        Debug::log("[RawSocketEngine] Already open");
        return true;
    }

    Debug::log("[RawSocketEngine] Opening raw socket for PID ", _my_pid);

    // Find network interface
    if (!find_network_interface()) {
        Debug::log("[RawSocketEngine] Failed to find suitable network interface");
        return false;
    }

    // Create raw socket
    if (!create_raw_socket()) {
        Debug::log("[RawSocketEngine] Failed to create raw socket");
        return false;
    }

    // Bind to interface
    if (!bind_to_interface()) {
        Debug::log("[RawSocketEngine] Failed to bind to interface");
        cleanup_socket();
        return false;
    }

    // Set non-blocking mode
    int flags = fcntl(_raw_socket_fd, F_GETFL, 0);
    if (fcntl(_raw_socket_fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        perror("[RawSocketEngine] fcntl F_SETFL failed");
        cleanup_socket();
        return false;
    }

    // Setup SIGIO for async notification
    if (!setup_sigio()) {
        Debug::log("[RawSocketEngine] Failed to setup SIGIO");
        cleanup_socket();
        return false;
    }

    // Start SIGIO monitoring thread
    start_sigio_thread();

    _open = true;
    Debug::log("[RawSocketEngine] Successfully opened on ", _interface_name,
               " (MAC: ", mac_to_str(_interface_mac), ")");
    return true;
}

inline void RawSocketEngine::close()
{
    if (!_open) {
        return;
    }

    Debug::log("[RawSocketEngine] Closing...");

    // Stop SIGIO thread first
    stop_sigio_thread();

    // Cleanup signal fd
    if (_signal_fd != -1) {
        ::close(_signal_fd);
        _signal_fd = -1;
    }

    // Cleanup socket
    cleanup_socket();

    _open = false;
    Debug::log("[RawSocketEngine] Closed");
}

inline void RawSocketEngine::set_rx_callback(RxCallback cb)
{
    _rx_callback = std::move(cb);
}

inline int RawSocketEngine::send(const Frame& frame)
{
    if (!_open) {
        Debug::log("[RawSocketEngine] send() while closed");
        return -1;
    }

    Debug::log("[RawSocketEngine] send(): ",
               "dst=", mac_to_str(Ethernet::from_bytes(frame.dst)),
               " src=", mac_to_str(Ethernet::from_bytes(frame.src)),
               " ethertype=0x", std::hex, static_cast<uint16_t>(frame.ethertype), std::dec,
               " payload_size=", static_cast<uint16_t>(frame.payload_size));

    if (send_raw_frame(frame)) {
        _frames_sent.fetch_add(1);
        return static_cast<int>(frame.payload_size);
    } else {
        Debug::log("[RawSocketEngine] Failed to send frame");
        return -1;
    }
}

inline const std::string& RawSocketEngine::get_interface_name() const
{
    return _interface_name;
}

inline Ethernet::Address RawSocketEngine::get_network_mac() const
{
    return _configured_mac;
}

inline void RawSocketEngine::dump_stats() const
{
    Debug::log("[RawSocketEngine] Stats:",
               " Interface=", _interface_name,
               " sent=", _frames_sent.load(),
               " received=", _frames_received.load(),
               " dropped=", _frames_dropped.load());
}

// ============================================================================
// Private Methods - Raw Socket Management
// ============================================================================

inline bool RawSocketEngine::create_raw_socket()
{
    _raw_socket_fd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    if (_raw_socket_fd == -1) {
        perror("[RawSocketEngine] socket(AF_PACKET) failed");
        return false;
    }

    Debug::log("[RawSocketEngine] Created raw socket fd=", _raw_socket_fd);
    return true;
}

inline bool RawSocketEngine::bind_to_interface()
{
    if (!get_interface_index()) {
        return false;
    }

    if (!get_interface_mac()) {
        return false;
    }

    struct sockaddr_ll sll = {};
    sll.sll_family = AF_PACKET;
    sll.sll_protocol = htons(ETH_P_ALL);
    sll.sll_ifindex = _interface_index;

    if (bind(_raw_socket_fd, (struct sockaddr*)&sll, sizeof(sll)) == -1) {
        perror("[RawSocketEngine] bind failed");
        return false;
    }

    Debug::log("[RawSocketEngine] Bound to interface ", _interface_name,
               " (index=", _interface_index, ")");
    return true;
}

inline void RawSocketEngine::cleanup_socket()
{
    if (_raw_socket_fd != -1) {
        ::close(_raw_socket_fd);
        _raw_socket_fd = -1;
    }
}

// ============================================================================
// Private Methods - SIGIO-Based Async I/O
// ============================================================================

inline bool RawSocketEngine::setup_sigio()
{
    // Block SIGIO in current thread so we can handle it via signalfd
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGIO);

    if (sigprocmask(SIG_BLOCK, &mask, nullptr) == -1) {
        perror("[RawSocketEngine] sigprocmask failed");
        return false;
    }

    // Create signalfd to receive SIGIO
    _signal_fd = signalfd(-1, &mask, SFD_NONBLOCK);
    if (_signal_fd == -1) {
        perror("[RawSocketEngine] signalfd failed");
        return false;
    }

    // Set socket owner to this process
    if (fcntl(_raw_socket_fd, F_SETOWN, _my_pid) == -1) {
        perror("[RawSocketEngine] fcntl F_SETOWN failed");
        return false;
    }

    // Enable SIGIO/FASYNC on socket
    int flags = fcntl(_raw_socket_fd, F_GETFL, 0);
    if (fcntl(_raw_socket_fd, F_SETFL, flags | O_ASYNC) == -1) {
        perror("[RawSocketEngine] fcntl F_SETFL O_ASYNC failed");
        return false;
    }

    Debug::log("[RawSocketEngine] SIGIO setup complete (signal_fd=", _signal_fd, ")");
    return true;
}

inline void RawSocketEngine::start_sigio_thread()
{
    _sigio_running.store(true);
    _sigio_thread = std::thread(&RawSocketEngine::sigio_monitor_thread, this);
}

inline void RawSocketEngine::stop_sigio_thread()
{
    _sigio_running.store(false);

    if (_sigio_thread.joinable()) {
        _sigio_thread.join();
    }
}

inline void RawSocketEngine::sigio_monitor_thread()
{
    Debug::log("[RawSocketEngine] SIGIO receiver thread ready on ", _interface_name);

    // First, drain any pending frames
    while (receive_frame()) {}

    while (_sigio_running.load()) {
        // Wait for SIGIO via signalfd with timeout
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(_signal_fd, &readfds);

        struct timeval timeout;
        timeout.tv_sec = 0;
        timeout.tv_usec = 100000; // 100ms timeout

        int ret = select(_signal_fd + 1, &readfds, nullptr, nullptr, &timeout);

        if (!_sigio_running.load()) {
            break;
        }

        if (ret < 0) {
            if (errno == EINTR) continue;
            perror("[RawSocketEngine] select failed");
            break;
        }

        if (ret == 0) {
            // Timeout - check for any frames anyway (poll fallback)
            while (receive_frame() && _sigio_running.load()) {}
            continue;
        }

        if (FD_ISSET(_signal_fd, &readfds)) {
            // Read and discard signal info
            struct signalfd_siginfo siginfo;
            ssize_t s = read(_signal_fd, &siginfo, sizeof(siginfo));
            if (s != sizeof(siginfo)) {
                if (errno != EAGAIN) {
                    perror("[RawSocketEngine] signalfd read failed");
                }
            }

            // Process all available frames
            while (receive_frame() && _sigio_running.load()) {
                // Loop until EAGAIN
            }
        }
    }

    Debug::log("[RawSocketEngine] SIGIO receiver thread stopped");
}

// ============================================================================
// Private Methods - Frame Processing
// ============================================================================

inline bool RawSocketEngine::receive_frame()
{
    Frame frame;
    struct sockaddr_ll from;
    socklen_t from_len = sizeof(from);

    ssize_t bytes = recvfrom(_raw_socket_fd, &frame, sizeof(frame), MSG_DONTWAIT,
                             (struct sockaddr*)&from, &from_len);

    if (bytes == -1) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return false; // No more frames
        }
        perror("[RawSocketEngine] recvfrom failed");
        return false;
    }

    if (bytes < static_cast<ssize_t>(Ethernet::HEADER_SIZE)) {
        Debug::log("[RawSocketEngine] Frame DROPPED: too small (", bytes, " < ", Ethernet::HEADER_SIZE, ")");
        _frames_dropped.fetch_add(1);
        return true;
    }

    frame.payload_size = bytes - Ethernet::HEADER_SIZE;

    // Filtro rápido: descarta IPv6 multicast (33:33:xx:xx:xx:xx) para reduzir carga
    // Esses frames são NDP/router solicitation e não são relevantes para nosso protocolo
    if (frame.dst[0] == 0x33 && frame.dst[1] == 0x33) {
        return true;  // Descarta silenciosamente, continua recebendo
    }

    // LOG: Mostra frames recebidos (após filtro IPv6)
    Debug::log("[RawSocketEngine] RAW_RECV bytes=", bytes,
               " src=", mac_to_str(Ethernet::from_bytes(frame.src)),
               " dst=", mac_to_str(Ethernet::from_bytes(frame.dst)),
               " ethertype=0x", std::hex, static_cast<uint16_t>(frame.ethertype), std::dec);

    if (is_frame_for_me(frame)) {
        _frames_received.fetch_add(1);

        Debug::log("[RawSocketEngine] RX: bytes=", bytes,
                   " dst=", mac_to_str(Ethernet::from_bytes(frame.dst)),
                   " src=", mac_to_str(Ethernet::from_bytes(frame.src)),
                   " ethertype=0x", std::hex, static_cast<uint16_t>(frame.ethertype), std::dec,
                   " payload=", static_cast<uint16_t>(frame.payload_size));

        if (_rx_callback) {
            _rx_callback(frame);
        }
    } else {
        Debug::log("[RawSocketEngine] Frame IGNORED: not for me (dst=",
                   mac_to_str(Ethernet::from_bytes(frame.dst)),
                   " mine=", mac_to_str(_configured_mac), ")");
    }

    return true;
}

inline bool RawSocketEngine::is_frame_for_me(const Frame& frame) const
{
    // Accept broadcast
    static const uint8_t broadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    if (std::memcmp(frame.dst, broadcast, 6) == 0) {
        return true;
    }

    // Accept unicast for this MAC
    if (std::memcmp(frame.dst, _configured_mac.bytes.data(), 6) == 0) {
        return true;
    }

    return false;
}

inline bool RawSocketEngine::send_raw_frame(const Frame& frame)
{
    struct sockaddr_ll dest = {};
    dest.sll_family = AF_PACKET;
    dest.sll_protocol = htons(frame.ethertype);
    dest.sll_ifindex = _interface_index;
    dest.sll_halen = ETH_ALEN;
    memcpy(dest.sll_addr, frame.dst, ETH_ALEN);

    ssize_t bytes_sent = sendto(_raw_socket_fd, &frame, frame.size_on_wire(),
                                0, (struct sockaddr*)&dest, sizeof(dest));

    if (bytes_sent == -1) {
        perror("[RawSocketEngine] sendto failed");
        return false;
    }

    if (bytes_sent != static_cast<ssize_t>(frame.size_on_wire())) {
        Debug::log("[RawSocketEngine] Partial send: ", bytes_sent,
                   "/", frame.size_on_wire(), " bytes");
        return false;
    }

    return true;
}

// ============================================================================
// Private Methods - Network Interface Management
// ============================================================================

inline bool RawSocketEngine::find_network_interface()
{
    struct ifaddrs* ifaddrs_ptr;
    if (getifaddrs(&ifaddrs_ptr) == -1) {
        perror("[RawSocketEngine] getifaddrs failed");
        return false;
    }

    for (struct ifaddrs* ifa = ifaddrs_ptr; ifa != nullptr; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr == nullptr) continue;
        if (ifa->ifa_flags & IFF_LOOPBACK) continue;
        if (!(ifa->ifa_flags & IFF_UP) || !(ifa->ifa_flags & IFF_RUNNING)) continue;
        if (ifa->ifa_addr->sa_family != AF_PACKET) continue;

        _interface_name = ifa->ifa_name;
        Debug::log("[RawSocketEngine] Found interface: ", _interface_name);

        freeifaddrs(ifaddrs_ptr);
        return true;
    }

    freeifaddrs(ifaddrs_ptr);
    Debug::log("[RawSocketEngine] No suitable network interface found");
    return false;
}

inline bool RawSocketEngine::get_interface_index()
{
    _interface_index = if_nametoindex(_interface_name.c_str());
    if (_interface_index == 0) {
        perror("[RawSocketEngine] if_nametoindex failed");
        return false;
    }

    Debug::log("[RawSocketEngine] Interface ", _interface_name,
               " has index ", _interface_index);
    return true;
}

inline bool RawSocketEngine::get_interface_mac()
{
    struct ifreq ifr = {};
    strncpy(ifr.ifr_name, _interface_name.c_str(), IFNAMSIZ - 1);

    if (ioctl(_raw_socket_fd, SIOCGIFHWADDR, &ifr) == -1) {
        perror("[RawSocketEngine] ioctl SIOCGIFHWADDR failed");
        return false;
    }

    memcpy(_interface_mac.bytes.data(), ifr.ifr_hwaddr.sa_data, 6);

    Debug::log("[RawSocketEngine] Interface MAC: ", mac_to_str(_interface_mac));
    return true;
}

// ============================================================================
// Static Utility Methods
// ============================================================================

inline std::string RawSocketEngine::mac_to_str(const Ethernet::Address& a)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf),
                  "%02X:%02X:%02X:%02X:%02X:%02X",
                  a.bytes[0], a.bytes[1], a.bytes[2],
                  a.bytes[3], a.bytes[4], a.bytes[5]);
    return std::string(buf);
}