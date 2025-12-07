#pragma once

#include <cstring>
#include <mutex>
#include <thread>
#include <atomic>
#include <random>
#include <chrono>
#include "ethernet.h"
#include "observer.h"
#include "debug.h"

// P6: Quadrantes Espaciais
enum Quadrant : uint8_t {
    QUADRANT_NONE   = 0,
    QUADRANT_NORTH  = 1,
    QUADRANT_SOUTH  = 2,
    QUADRANT_EAST   = 3,
    QUADRANT_WEST   = 4
};

inline const char* quadrant_str(Quadrant q) {
    switch (q) {
        case QUADRANT_NORTH: return "NORTH";
        case QUADRANT_SOUTH: return "SOUTH";
        case QUADRANT_EAST:  return "EAST";
        case QUADRANT_WEST:  return "WEST";
        default: return "NONE";
    }
}

// Buffer de Frame com metadados P6
template<typename T>
struct Buffer {
    T data;
    bool quadrant_changed{false};
    Quadrant new_quadrant{QUADRANT_NONE};
};

// NIC com duas engines: RawEngine (inter-VM) e SharedEngine (intra-VM)
template <typename RawEngine, typename SharedEngine>
class NIC
    : public Ethernet
    , public Conditionally_Data_Observed<Buffer<Ethernet::Frame>, Ethernet::Protocol>
{
public:
    // ===================================================
    // TYPES AND CONSTANTS
    // ===================================================
    static constexpr unsigned int MTU = Ethernet::PAYLOAD_MTU;
    static constexpr unsigned int BUFFER_SIZE = 32;

    using Address         = Ethernet::Address;
    using Protocol_Number = Ethernet::Protocol;
    using Frame           = Ethernet::Frame;
    using BufferType      = Buffer<Frame>;
    using ProtocolType    = Protocol_Number;
    using BufferT         = BufferType;

    using ObservedBase = Conditionally_Data_Observed<BufferType, Protocol_Number>;
    using Observer     = Conditional_Data_Observer<BufferType, Protocol_Number>;

    // ===================================================
    // CONSTRUCTOR / DESTRUCTOR
    // ===================================================
    NIC(RawEngine& raw_engine, SharedEngine& shared_engine,
        bool is_rsu = false, Quadrant initial_quadrant = QUADRANT_NONE)
        : _raw(raw_engine)
        , _shared(shared_engine)
        , _head(0)
        , _tail(0)
        , _is_rsu(is_rsu)
        , _current_quadrant(initial_quadrant)
    {
        _mac = _raw.get_network_mac();
        Debug::log("[NIC] Initialized with MAC: ", mac_to_str(_mac),
                   " is_rsu=", _is_rsu,
                   " quadrant=", quadrant_str(_current_quadrant));

        _raw.set_rx_callback(
            [this](const Frame& f) { this->dispatch_frame(f); });

        _shared.set_rx_callback(
            [this](const Frame& f) { this->dispatch_frame(f); });
    }

    ~NIC() {
        stop_quadrant_rotation();
    }

    // ===================================================
    // LIFECYCLE
    // ===================================================
    bool open() {
        bool ok_raw    = _raw.open();
        bool ok_shared = _shared.open();
        return ok_raw && ok_shared;
    }

    void close() {
        stop_quadrant_rotation();
        _raw.close();
        _shared.close();
    }

    // ===================================================
    // SEND / RECEIVE
    // ===================================================
    int send(Address src, Address dst, Protocol_Number prot, const void* data, unsigned int size)
    {
        Debug::log("[NIC] SEND src=", mac_to_str(src), " dst=", mac_to_str(dst),
                   " prot=0x", std::hex, prot, std::dec, " size=", size);

        if (size > MTU) {
            Debug::log("[NIC] send(): size ", size, " > MTU ", MTU);
            return -1;
        }

        Frame frame;
        Ethernet::to_bytes(dst, frame.dst);
        Ethernet::to_bytes(src, frame.src);
        frame.ethertype = prot;
        frame.set_payload(data, static_cast<uint16_t>(size));

        int result = 0;

        Address vm_bc_addr = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

        if (dst == vm_bc_addr) {
            result = _raw.send(frame);
            Debug::log("[NIC] TX Inter-VM via Raw");
        } else if (dst == _mac) {
            result = _shared.send(frame);
            Debug::log("[NIC] TX Intra-VM via Shared");
        }

        return result;
    }

    int receive(BufferType* buf, Address* src, Address* dst, void* data, unsigned int size)
    {
        Frame& f = buf->data;

        if (src) *src = Ethernet::from_bytes(f.src);
        if (dst) *dst = Ethernet::from_bytes(f.dst);

        unsigned int copy_len = (size < f.payload_size) ? size : f.payload_size;
        std::memcpy(data, f.payload, copy_len);

        return static_cast<int>(copy_len);
    }

    void free(BufferType* buf)
    {
        if (!buf) return;

        std::lock_guard<std::mutex> lock(_ring_mutex);

        ptrdiff_t index = buf - _buffer_ring;
        if (index < 0 || index >= static_cast<ptrdiff_t>(BUFFER_SIZE)) {
            return;
        }

        _tail = (_tail + 1) % BUFFER_SIZE;
    }

    // ===================================================
    // ACCESSORS
    // ===================================================
    const Address& address() const { return _mac; }

    RawEngine& raw_engine() { return _raw; }
    SharedEngine& shared_engine() { return _shared; }

    // ===================================================
    // OBSERVER MANAGEMENT
    // ===================================================
    void attach(Observer* observer, Protocol_Number prot) {
        ObservedBase::attach(observer, prot);
    }

    void detach(Observer* observer, Protocol_Number prot) {
        ObservedBase::detach(observer, prot);
    }

    void interrupt_observers(Protocol_Number prot) {
        ObservedBase::notify(prot, nullptr);
    }

    // ===================================================
    // P6: QUADRANT MANAGEMENT
    // ===================================================
    Quadrant get_quadrant() const {
        return _current_quadrant;
    }

    void set_quadrant(Quadrant quadrant) {
        Debug::log("[NIC] Quadrant changed: ", quadrant_str(_current_quadrant),
                   " -> ", quadrant_str(quadrant));
        _current_quadrant = quadrant;
    }

    bool is_rsu() const {
        return _is_rsu;
    }

    void start_quadrant_rotation() {
        if (_is_rsu) {
            Debug::log("[NIC] RSU does not rotate quadrants");
            return;
        }
        if (_quadrant_thread_running.load()) {
            Debug::log("[NIC] Quadrant rotation already running");
            return;
        }

        _quadrant_rotation_enabled.store(true);
        _quadrant_thread_running.store(true);
        _quadrant_thread = std::thread(&NIC::quadrant_rotation_thread_func, this);
        Debug::log("[NIC] Quadrant rotation thread started");
    }

    void stop_quadrant_rotation() {
        if (!_quadrant_thread_running.load()) {
            return;
        }

        _quadrant_thread_running.store(false);

        if (_quadrant_thread.joinable()) {
            _quadrant_thread.join();
        }
        Debug::log("[NIC] Quadrant rotation thread stopped");
    }

    void enable_quadrant_rotation(bool enabled) {
        _quadrant_rotation_enabled.store(enabled);
        Debug::log("[NIC] Quadrant rotation ", enabled ? "enabled" : "disabled");
    }

    bool is_quadrant_rotation_enabled() const {
        return _quadrant_rotation_enabled.load();
    }

private:
    // ===================================================
    // QUADRANT ROTATION THREAD
    // ===================================================
    void quadrant_rotation_thread_func() {
        Debug::log("[NIC] Quadrant rotation thread running");

        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<int> dist(1, 4);

        while (_quadrant_thread_running.load()) {
            for (int i = 0; i < 100 && _quadrant_thread_running.load(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }

            if (!_quadrant_thread_running.load()) break;

            if (!_quadrant_rotation_enabled.load()) {
                continue;
            }

            Quadrant new_quad;
            do {
                new_quad = static_cast<Quadrant>(dist(gen));
            } while (new_quad == _current_quadrant);

            Debug::log("[NIC] Quadrant rotation: ", quadrant_str(_current_quadrant),
                       " -> ", quadrant_str(new_quad));

            _current_quadrant = new_quad;
            _pending_new_quadrant = new_quad;
            _quadrant_change_pending.store(true);
        }

        Debug::log("[NIC] Quadrant rotation thread stopped");
    }

    // ===================================================
    // FRAME DISPATCH (RX)
    // ===================================================
    void dispatch_frame(const Frame& frame)
    {
        Debug::log("[NIC] RX frame proto=0x", std::hex, frame.ethertype, std::dec);

        Address dst = Ethernet::from_bytes(frame.dst);
        Address broadcast_addr{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

        // Filtragem: aceita se for pra mim ou broadcast
        if (dst != _mac && dst != broadcast_addr) {
            return;
        }

        // P6: Filtro de quadrante (simula distância física)
        if (_current_quadrant != QUADRANT_NONE && frame.payload_size >= 10) {
            uint8_t frame_quadrant = frame.payload[8];

            if (frame_quadrant != QUADRANT_NONE &&
                frame_quadrant != static_cast<uint8_t>(_current_quadrant)) {
                Debug::log("[NIC] Frame DROPPED: quadrant mismatch (frame=",
                           quadrant_str(static_cast<Quadrant>(frame_quadrant)),
                           " != NIC=", quadrant_str(_current_quadrant), ")");
                return;
            }
        }

        Debug::log("[NIC] Frame accepted -> passing to Protocol");

        BufferType* buf = alloc_internal();
        if (!buf) {
            return;
        }

        buf->data = frame;

        if (_quadrant_change_pending.exchange(false)) {
            buf->quadrant_changed = true;
            buf->new_quadrant = _pending_new_quadrant;
            Debug::log("[NIC] Quadrant change notification: ", quadrant_str(buf->new_quadrant));
        } else {
            buf->quadrant_changed = false;
            buf->new_quadrant = _current_quadrant;
        }

        Debug::log("[NIC] Notifying protocol 0x", std::hex, frame.ethertype, std::dec);
        if (!ObservedBase::notify(frame.ethertype, buf)) {
            Debug::log("[NIC] No observer for protocol 0x", std::hex, frame.ethertype, std::dec);
            free(buf);
        }
    }

    // ===================================================
    // HELPERS
    // ===================================================
    BufferType* alloc_internal()
    {
        std::lock_guard<std::mutex> lock(_ring_mutex);

        uint32_t next_head = (_head + 1) % BUFFER_SIZE;
        if (next_head == _tail) {
            return nullptr;
        }

        BufferType* buf = &_buffer_ring[_head];
        _head = next_head;
        return buf;
    }

    std::string mac_to_str(const Address& a) const {
        char buf[32];
        std::snprintf(buf, sizeof(buf),
                      "%02X:%02X:%02X:%02X:%02X:%02X",
                      a.bytes[0], a.bytes[1], a.bytes[2],
                      a.bytes[3], a.bytes[4], a.bytes[5]);
        return std::string(buf);
    }

    // ===================================================
    // MEMBERS
    // ===================================================
    Address       _mac;
    RawEngine&    _raw;
    SharedEngine& _shared;

    BufferType _buffer_ring[BUFFER_SIZE];
    uint32_t   _head;
    uint32_t   _tail;
    std::mutex _ring_mutex;

    bool     _is_rsu;
    Quadrant _current_quadrant;

    std::thread          _quadrant_thread;
    std::atomic<bool>    _quadrant_thread_running{false};
    std::atomic<bool>    _quadrant_rotation_enabled{false};
    std::atomic<bool>    _quadrant_change_pending{false};
    Quadrant             _pending_new_quadrant{QUADRANT_NONE};
};