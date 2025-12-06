#pragma once

#include <iostream>
#include "debug.h"
#include <cstdint>
#include <cstring>
#include <atomic>
#include <thread>
#include <mutex>
#include <chrono>
#include <vector>
#include <cmath>
#include <sys/time.h>  // For adjtime(), settimeofday()
#include <iomanip>
#include "observer.h"
#include "ptp_message.h"
#include "ipc.h"
#include "sniffer.h"
#include "group_manager.h"           // P6: Group management
#include "join_message.h"            // P6: JOIN message
#include "key_distribution_message.h" // P6: KEY_DISTRIBUTION message
#include "mac_generator.h"           // P6: MAC generation/verification

template <typename NIC>
class Protocol : private NIC::Observer
{
public:
    using NIC_Address = typename NIC::Address;
    using Protocol_Number = typename NIC::ProtocolType;
    using BufferType = typename NIC::BufferT;
    using ObserverBase = typename NIC::Observer;

    // ===================================================
    // ADDRESS SYSTEM: Physical Address + Virtual Port
    // MAC: 5 bytes VM ID + 1 byte especialização do processo
    // Port: porta virtual dentro do processo (gerenciada pelo Protocol)
    // ===================================================
    struct Address {
        NIC_Address paddr;      // Physical address (MAC): 5 bytes VM + 1 byte especialização
        unsigned int port;      // Virtual port dentro do processo

        Address() : port(0) {}

        // Construtor que extrai porta automaticamente do MAC
        Address(const NIC_Address& pa) : paddr(pa), port(static_cast<unsigned int>(pa.bytes[5])) {}

        // Construtor que permite especificar porta explicitamente (para broadcast)
        Address(const NIC_Address& pa, unsigned int p) : paddr(pa), port(p) {}

        // Extrai especialização do último byte do MAC
        unsigned int specialization() const {
            return static_cast<unsigned int>(paddr.bytes[5]);
        }

        bool operator==(const Address& other) const {
            return paddr == other.paddr && port == other.port;
        }

        bool operator!=(const Address& other) const {
            return !(*this == other);
        }
    };

    // ===================================================
    // PROTOCOL HEADER (portas virtuais + dados)
    // ===================================================
    struct Header {
        std::uint16_t src_port;     // Source virtual port
        std::uint16_t dst_port;     // Destination virtual port
        std::uint16_t size;         // Payload size
        std::uint16_t checksum;     // Simple checksum (optional)
        std::uint8_t  quadrant;     // P6: Sender's quadrant (1-4, or 0=NONE)
        std::uint8_t  reserved;     // Padding for alignment

        Header() : src_port(0), dst_port(0), size(0), checksum(0), quadrant(0), reserved(0) {}

        Header(std::uint16_t sp, std::uint16_t dp, std::uint16_t sz, std::uint8_t quad = 0)
            : src_port(sp), dst_port(dp), size(sz), checksum(0), quadrant(quad), reserved(0) {}
    } __attribute__((packed));

    // ===================================================
    // CONSTANTS
    // ===================================================
    static constexpr unsigned int MTU = NIC::MTU - sizeof(Header);
    static constexpr Protocol_Number PROTOCOL_NUMBER = 0x88B5; // Test protocol
    static constexpr unsigned int PTP_PORT = 0xFE;  // Special port for PTP messages

    // ===================================================
    // SINGLETON API
    // ===================================================
    static Protocol& instance()
    {
        static Protocol _instance;
        static bool attached = false;
        if (!attached) {
            _instance.attach_impl();
            attached = true;
        }
        return _instance;
    }

    static int send(const Address& from, const Address& to, const void* data, unsigned int size)
    {
        return instance().send_impl(from, to, data, size);
    }

    // Overload para manter compatibilidade (usa porta do MAC)
    // Requires NIC singleton
    static int send(const Address& to, const void* data, unsigned int size)
    {
        Address from(NIC::address());  // Porta = último byte do MAC
        return instance().send_impl(from, to, data, size);
    }

    static int receive(Address* from, void* data, unsigned int size, unsigned int local_port)
    {
        return instance().receive_impl(from, data, size, local_port);
    }

    static void attach()
    {
        instance().attach_impl();
    }

    static void detach()
    {
        instance().detach_impl();
    }

    // Constructor for process-specific instances (non-singleton)
    // P6: Adicionado is_rsu e quadrant para GroupManager
    Protocol(NIC* nic, uint32_t origin = 0, bool is_rsu = false, Quadrant quadrant = QUADRANT_NONE)
        : _nic(nic)
        , _local_port(1)
        , _origin(origin)
        , _ptp_running(false)
        , _ipc_running(false)
        , _timeout_running(false)
        , _group_manager(origin, is_rsu, quadrant)  // P6: Initialize GroupManager
    {
        Debug::log("[Protocol] Initialized with origin=", origin,
                   " is_rsu=", is_rsu,
                   " quadrant=", quadrant_str(quadrant));
        if (_nic) {
            attach_impl();
        }
    }

    // ===================================================
    // IMPLEMENTATION METHODS - Defined in .cpp (public for Communicator)
    // ===================================================
    int send_impl(const Address& from, const Address& to, const void* data, unsigned int size);

    int receive_impl(Address* from, void* data, unsigned int size, unsigned int local_port);

    void attach_impl();
    void detach_impl();

    // ===================================================
    // PTP (Precision Time Protocol) METHODS
    // ===================================================

    /**
     * Initialize as PTP master (RSU - Road Sign Unit)
     * @param sync_period_us Period between SYNC broadcasts (default: 1 second)
     * @param adjust_kernel_clock If true, adjusts system clock (requires root)
     */
    void init_ptp_master(uint32_t sync_period_us = 1000000, bool adjust_kernel_clock = false);

    /**
     * Initialize as PTP slave (normal vehicle)
     * @param max_drift_us Maximum drift before requesting sync (default: 100ms)
     * @param adjust_kernel_clock If true, adjusts system clock (requires root)
     */
    void init_ptp_slave(uint32_t max_drift_us = 100000, bool adjust_kernel_clock = false);

    /**
     * Get synchronized timestamp using PTP-corrected clock
     * @return Current time in microseconds (local time + clock offset)
     */
    uint64_t get_sync_timestamp_us() const;

    /**
     * Stop PTP threads and cleanup
     */
    void stop_ptp();

    /**
     * Get current clock offset (for debugging/monitoring)
     * @return Clock offset in microseconds
     */
    int64_t get_clock_offset() const {
        return _ptp_state.clock_offset.load();
    }

    /**
     * Check if PTP is synchronized (after first offset calculation)
     * @return True if synchronized, false otherwise
     */
    bool is_synchronized() const {
        return _ptp_state.is_synchronized.load();
    }

    /**
     * Get current jitter in microseconds
     * @return Jitter value (variation between consecutive offsets)
     */
    int64_t get_jitter_us() const {
        return _ptp_state.jitter_us.load();
    }

    /**
     * Get current drift rate in parts per million
     * @return Drift rate in ppm
     */
    int64_t get_drift_rate_ppm() const {
        return _ptp_state.drift_rate_ppm.load();
    }

    // ===================================================
    // IPC (Inter-Process Communication) METHODS
    // ===================================================

    /**
     * Initialize IPC receiver thread (Gateway only)
     * Reads messages from IPC ring buffer and forwards to network
     */
    void init_ipc();

    /**
     * Stop IPC thread and cleanup
     */
    void stop_ipc();

    // ===================================================
    // P6: SECURITY AND GROUP MANAGEMENT METHODS
    // ===================================================

    /**
     * Get reference to GroupManager (for Component to access session_key)
     * @return Reference to GroupManager
     */
    GroupManager& get_group_manager() {
        return _group_manager;
    }

    /**
     * Send JOIN message to RSU when entering a quadrant
     * @param quadrant Quadrant to join (1-4)
     */
    void send_join(Quadrant quadrant);

    /**
     * Send KEY_DISTRIBUTION message (RSU only)
     * Broadcasts session_key to all members in the quadrant
     * @param quadrant Quadrant to distribute key for
     */
    void send_key_distribution(Quadrant quadrant);

    /**
     * Initialize member timeout thread (RSU only)
     * Periodically checks for inactive members and removes them
     */
    void init_member_timeout_thread();

    /**
     * Stop member timeout thread
     */
    void stop_member_timeout_thread();

    /**
     * Handle JOIN message received from a vehicle
     * RSU only: adds vehicle to group and sends KEY_DISTRIBUTION
     * @param join_msg JOIN message
     * @param sender Address of sender
     */
    void handle_join(const JoinMessage& join_msg, const Address& sender);

    /**
     * Handle KEY_DISTRIBUTION message received from RSU
     * Vehicle only: stores session_key from RSU
     * @param key_msg KEY_DISTRIBUTION message
     */
    void handle_key_distribution(const KeyDistributionMessage& key_msg);

private:
    Protocol()
        : _nic(nullptr)
        , _local_port(1)
        , _origin(0)
        , _ptp_running(false)
        , _ipc_running(false)
        , _timeout_running(false)
        , _group_manager(0, false, QUADRANT_NONE) {}

    // ===================================================
    // HELPER METHODS - Defined in .cpp
    // ===================================================
    std::uint16_t calculate_checksum(const Header* header, const void* data, unsigned int size);

    // ===================================================
    // PTP PRIVATE METHODS - Defined in .cpp
    // ===================================================

    /**
     * PTP master thread function (RSU only)
     * Periodically broadcasts 2 consecutive SYNC messages
     */
    void ptp_master_thread_func();

    /**
     * PTP receiver thread function (both master and slave)
     * Receives and processes incoming PTP messages
     */
    void ptp_receiver_thread_func();

    /**
     * Adjust kernel system clock (requires root privileges)
     * @param offset_us Offset in microseconds to adjust
     * @return true if successful, false if failed (no permissions)
     */
    bool adjust_kernel_clock(int64_t offset_us);

    /**
     * Update PTP metrics (jitter, drift rate) based on offset history
     * Should be called after each offset calculation
     */
    void update_metrics();

    /**
     * Get local (uncorrected) timestamp
     * @return Current time in microseconds
     */
    static uint64_t get_local_timestamp_us();

    // ===================================================
    // IPC PRIVATE METHODS
    // ===================================================

    /**
     * IPC receiver thread function (Gateway only)
     * Reads from IPC ring buffer (Components→Gateway) and forwards to network
     */
    void ipc_receiver_thread_func();

    /**
     * Network → IPC receiver thread (Gateway only)
     * Consumes frames from NIC observer queue and writes to IPC (Gateway→Components)
     */
    void network_to_ipc_thread_func();

    // ===================================================
    // P6: SECURITY AND GROUP MANAGEMENT PRIVATE METHODS
    // ===================================================

    /**
     * Member timeout thread function (RSU only)
     * Periodically checks for inactive members and removes them after 10s timeout
     */
    void member_timeout_thread_func();

    // ===================================================
    // OBSERVER CALLBACK - Inherited from base class
    // The base class update() queues buffers for receive() to consume
    // ==================================================

    // ===================================================
    // PTP STATE (2-message algorithm)
    // ===================================================
    struct PTPState {
        std::atomic<bool> is_master;           // True if this is RSU (master)
        std::atomic<int64_t> clock_offset;     // Offset to add to local time (microseconds)
        std::atomic<uint64_t> last_sync_time;  // Last successful sync timestamp
        std::atomic<uint32_t> sync_period_us;  // How often to sync (for master)
        std::atomic<bool> adjust_kernel;       // If true, adjust system clock (needs root)
        std::atomic<bool> is_synchronized;     // True after first offset calculation
        std::atomic<int64_t> jitter_us;        // Jitter in microseconds
        std::atomic<int64_t> drift_rate_ppm;   // Clock drift rate in parts per million
        std::mutex ptp_mutex;                  // Mutex for PTP operations

        // Para slave: armazenar timestamps das 2 mensagens
        uint64_t msg1_t1;      // T1 da MSG1 (master send)
        uint64_t msg1_t2;      // T2 da MSG1 (slave receive)
        uint64_t msg2_t4;      // T4 da MSG2 (master send)
        uint64_t msg2_t3;      // T3 da MSG2 (slave receive)
        bool msg1_received;    // Flag indicating MSG1 was received

        std::vector<int64_t> offset_history;  // Last 100 offsets for metrics

        PTPState()
            : is_master(false), clock_offset(0), last_sync_time(0),
              sync_period_us(1000000), adjust_kernel(false), is_synchronized(false),
              jitter_us(0), drift_rate_ppm(0),
              msg1_t1(0), msg1_t2(0), msg2_t4(0), msg2_t3(0), msg1_received(false) {}
    };

private:
    NIC* _nic;
    unsigned int _local_port;
    uint32_t _origin;  // Origin ID for PTP messages

    // PTP state and threads
    PTPState _ptp_state;
    std::thread _ptp_master_thread;    // For RSU: broadcasts 2 consecutive sync messages
    std::thread _ptp_receiver_thread;  // For all: receives and processes PTP messages
    std::atomic<bool> _ptp_running;    // Flag to control PTP threads

    // IPC state and threads
    std::thread _ipc_receiver_thread;  // For Gateway: reads IPC and notifies observers
    std::atomic<bool> _ipc_running;    // Flag to control IPC thread
    std::thread _net_to_ipc_thread;    // For Gateway: reads NIC and writes to IPC

    // P6: Group management state and threads
    GroupManager _group_manager;              // Group and security manager
    std::thread _member_timeout_thread;       // For RSU: checks member timeouts
    std::atomic<bool> _timeout_running;       // Flag to control timeout thread
};

// ===================================================
// IPC METHOD IMPLEMENTATIONS (Inline)
// ===================================================

template <typename NIC>
void Protocol<NIC>::init_ipc()
{
    Debug::log("[Protocol::init_ipc] Initializing IPC shared memory");

    // Inicializa IPC (cria shared memory e eventfds)
    IPC::initialize();

    Debug::log("[Protocol::init_ipc] Starting IPC receiver thread");

    _ipc_running = true;
    _ipc_receiver_thread = std::thread(&Protocol::ipc_receiver_thread_func, this);

    Debug::log("[Protocol::init_ipc] Starting Network→IPC thread");
    _net_to_ipc_thread = std::thread(&Protocol::network_to_ipc_thread_func, this);
}

template <typename NIC>
void Protocol<NIC>::stop_ipc()
{
    Debug::log("[Protocol::stop_ipc] Stopping IPC receiver thread");

    _ipc_running = false;

    // Acorda quem estiver bloqueado em ObserverBase::updated() (NIC queue)
    // para permitir término imediato do thread Network→IPC
    if (_nic) {
        _nic->interrupt_observers(PROTOCOL_NUMBER);
    } else {
        NIC::interrupt(PROTOCOL_NUMBER);
    }

    if (_ipc_receiver_thread.joinable()) {
        _ipc_receiver_thread.join();
    }

    if (_net_to_ipc_thread.joinable()) {
        _net_to_ipc_thread.join();
    }

    // Limpa IPC (remove shared memory)
    IPC::cleanup();
}

template <typename NIC>
void Protocol<NIC>::ipc_receiver_thread_func()
{
    Debug::log("[Protocol::ipc_receiver_thread_func] IPC receiver thread started");

    while (_ipc_running) {
        uint16_t src_port, dst_port;
        uint8_t buffer[IPC::MTU];

        // Bloqueia até mensagem chegar (via ring buffer Components→Gateway)
        int bytes = IPC::gateway_receive(&src_port, &dst_port, buffer, IPC::MTU);

        if (bytes > 0 && _ipc_running) {
            Debug::log("[Protocol::ipc_receiver_thread_func] Received ", bytes, " bytes from port ", src_port, " to port ", dst_port);

            // Encaminhar para a rede via Protocol::send_impl
            // from: MAC local da NIC + src_port
            NIC_Address self_mac = _nic ? _nic->address_impl() : NIC::address();
            Address from(self_mac, static_cast<unsigned int>(src_port));

            // to: Broadcast (FF:FF:FF:FF:FF:FF, porta=0xFF) ou unicast intra-VM (MAC local, porta específica)
            Address to;
            if (dst_port == 0xFF || dst_port == 255 || dst_port == 0xFFFF) {
                NIC_Address broadcast_mac{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
                to = Address(broadcast_mac, 0xFF);
            } else {
                to = Address(self_mac, static_cast<unsigned int>(dst_port));
            }

            int sent = this->send_impl(from, to, buffer, static_cast<unsigned int>(bytes));
            Debug::log("[Protocol::ipc_receiver_thread_func] Forwarded to network: ", sent, " bytes");
        }
    }

    Debug::log("[Protocol::ipc_receiver_thread_func] IPC receiver thread stopped");
}

template <typename NIC>
void Protocol<NIC>::network_to_ipc_thread_func()
{
    Debug::log("[Protocol::network_to_ipc_thread_func] Network→IPC thread started");

    while (_ipc_running) {
        // Aguarda frame do NIC para este protocolo
        BufferType* buf = ObserverBase::updated();
        if (!buf) {
            // Interrompido; pequena pausa para evitar busy-loop
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        NIC_Address src_mac, dst_mac;
        std::uint8_t frame_payload[1500];

        int frame_size = _nic ? _nic->receive_impl(buf, &src_mac, &dst_mac,
                                                   frame_payload, sizeof(frame_payload))
                              : NIC::receive(buf, &src_mac, &dst_mac,
                                             frame_payload, sizeof(frame_payload));

        if (_nic) _nic->free_impl(buf); else NIC::free(buf);

        if (frame_size < static_cast<int>(sizeof(Header))) {
            Debug::log("[Protocol::network_to_ipc_thread_func] Frame too small, ignoring");
            continue;
        }

        // Extrai header do protocolo e payload
        Header header;
        std::memcpy(&header, frame_payload, sizeof(Header));

        unsigned int payload_size = header.size;
        unsigned int available = static_cast<unsigned int>(frame_size - sizeof(Header));
        if (payload_size > available) {
            payload_size = available; // Trunca se header inconsistente
        }
        if (payload_size > IPC::MTU) {
            payload_size = IPC::MTU; // Garante MTU do IPC
        }

        // Encaminha para o ring IPC Gateway→Components (dst_port 0xFFFF = broadcast)
        int written = IPC::gateway_send(
            header.src_port,
            header.dst_port,
            frame_payload + sizeof(Header),
            payload_size
        );

        Debug::log("[Protocol::network_to_ipc_thread_func] Delivered to IPC dst_port=",
                   static_cast<unsigned int>(header.dst_port),
                   " bytes=", written);
        if (payload_size > 0) {
            Sniffer::log_message("Protocol RX→IPC", frame_payload + sizeof(Header), static_cast<uint16_t>(payload_size));
        }
    }

    Debug::log("[Protocol::network_to_ipc_thread_func] Network→IPC thread stopped");
}

// ===================================================
// CORE PROTOCOL METHOD IMPLEMENTATIONS
// ===================================================

template <typename NIC>
int Protocol<NIC>::send_impl(const Address& from, const Address& to, const void* data, unsigned int size)
{
    // Validate payload size against protocol MTU
    if (size > MTU) {
        Debug::log("[Protocol] send(): size ", size, " > MTU ", MTU);
        return -1;
    }

    // Monta header do protocolo com portas virtuais - usa porta do from
    // P6: Obtém quadrante da NIC
    std::uint8_t my_quadrant = _nic ? _nic->get_quadrant() : NIC::instance().get_quadrant();
    Header header(static_cast<std::uint16_t>(from.port),
                 static_cast<std::uint16_t>(to.port),
                 static_cast<std::uint16_t>(size),
                 my_quadrant);

    // Calcula checksum simples (soma dos bytes)
    header.checksum = calculate_checksum(&header, data, size);

    // Monta payload: Header + Data
    unsigned int total_size = sizeof(Header) + size;
    std::uint8_t payload[total_size];

    std::memcpy(payload, &header, sizeof(Header));
    if (size > 0) {
        std::memcpy(payload + sizeof(Header), data, size);
    }

    // Prefer instance NIC when available; fallback to singleton NIC
    {
        // Cópias locais para evitar binding de campos packed
        std::uint16_t src_p = header.src_port;
        std::uint16_t dst_p = header.dst_port;
        Debug::log("[Protocol] SEND src_port=", src_p,
                  " dst_port=", dst_p,
                  " size=", size);
        // Sniff do conteúdo da mensagem (sem header do protocolo)
        Sniffer::log_message("Protocol TX", static_cast<const uint8_t*>(data), static_cast<uint16_t>(size));
    }
    int sent = 0;
    if (_nic) {
        sent = _nic->send_impl(from.paddr, to.paddr, PROTOCOL_NUMBER, payload, total_size);
    } else {
        sent = NIC::send(from.paddr, to.paddr, PROTOCOL_NUMBER, payload, total_size);
    }
    Debug::log("[Protocol] SEND result bytes=", sent);
    return sent;
}

template <typename NIC>
int Protocol<NIC>::receive_impl(Address* from, void* data, unsigned int size, unsigned int local_port)
{
    // Usa Observer pattern - bloqueia até ter dados; interrupção via NIC::interrupt()
    BufferType* buf = ObserverBase::updated();
    if (!buf) {
        return -1; // interrupção explícita: evento nulo acorda e sai
    }

    // Extrai frame da NIC (prefer instância; fallback singleton)
    NIC_Address src_mac, dst_mac;
    std::uint8_t frame_payload[1500];  // Ethernet MTU

    int frame_size = _nic ? _nic->receive_impl(buf, &src_mac, &dst_mac,
                                               frame_payload, sizeof(frame_payload))
                          : NIC::receive(buf, &src_mac, &dst_mac,
                                         frame_payload, sizeof(frame_payload));

    if (frame_size < static_cast<int>(sizeof(Header))) {
        Debug::log("[Protocol] receive(): frame too small");
        NIC::free(buf);
        return -1;
    }

    // Extrai header do protocolo
    Header header;
    std::memcpy(&header, frame_payload, sizeof(Header));

    // Protocol não filtra por porta - apenas por ethertype (já feito pela NIC)
    // A porta de destino está no header e será retornada no Address
    // Filtragem por porta é responsabilidade da aplicação (Component/Communicator)

    // Extrai dados
    unsigned int payload_size = header.size;
    if (payload_size > size) {
        payload_size = size; // Trunca se buffer pequeno
    }

    if (payload_size > 0) {
        std::memcpy(data, frame_payload + sizeof(Header), payload_size);
    }

    // Preenche endereço de origem (MAC + porta virtual do header)
    if (from) {
        from->paddr = src_mac;
        from->port = header.src_port;
    }

    {
        std::uint16_t src_p = header.src_port;
        std::uint16_t dst_p = header.dst_port;
        Debug::log("[Protocol] DELIVER src_port=", src_p,
                  " dst_port=", dst_p,
                  " payload_size=", payload_size);
        Sniffer::log_message("Protocol RX", frame_payload + sizeof(Header), static_cast<uint16_t>(payload_size));
    }

    if (_nic) _nic->free_impl(buf);
    else NIC::free(buf);
    return static_cast<int>(payload_size);
}

template <typename NIC>
void Protocol<NIC>::attach_impl()
{
    // Attach to instance NIC when available; fallback to singleton
    if (_nic) {
        static_cast<typename NIC::ObservedBase*>(_nic)->attach(static_cast<typename NIC::Observer*>(this), PROTOCOL_NUMBER);
        Debug::log("[Protocol] Attached to NIC instance for protocol 0x",
                  std::hex, PROTOCOL_NUMBER, std::dec);
    } else {
        NIC::attach(static_cast<typename NIC::Observer*>(this), PROTOCOL_NUMBER);
        Debug::log("[Protocol] Attached to NIC singleton for protocol 0x",
                  std::hex, PROTOCOL_NUMBER, std::dec);
    }
}

template <typename NIC>
void Protocol<NIC>::detach_impl()
{
    if (_nic) {
        static_cast<typename NIC::ObservedBase*>(_nic)->detach(static_cast<typename NIC::Observer*>(this), PROTOCOL_NUMBER);
    } else {
        NIC::detach(static_cast<typename NIC::Observer*>(this), PROTOCOL_NUMBER);
    }
}

template <typename NIC>
std::uint16_t Protocol<NIC>::calculate_checksum(const Header* header, const void* data, unsigned int size)
{
    std::uint16_t sum = 0;

    // Soma header (exceto checksum)
    sum += header->src_port + header->dst_port + header->size;

    // Soma dados
    const std::uint8_t* bytes = static_cast<const std::uint8_t*>(data);
    for (unsigned int i = 0; i < size; ++i) {
        sum += bytes[i];
    }

    return sum;
}

// ===================================================
// PTP (Precision Time Protocol) IMPLEMENTATION
// ===================================================

template <typename NIC>
uint64_t Protocol<NIC>::get_local_timestamp_us()
{
    auto now = std::chrono::system_clock::now();
    auto duration = now.time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
}

template <typename NIC>
uint64_t Protocol<NIC>::get_sync_timestamp_us() const
{
    uint64_t local_time = get_local_timestamp_us();
    int64_t offset = _ptp_state.clock_offset.load();
    return local_time + offset;
}

template <typename NIC>
void Protocol<NIC>::init_ptp_master(uint32_t sync_period_us, bool adjust_kernel_clock)
{
    _ptp_state.is_master = true;
    _ptp_state.sync_period_us = sync_period_us;
    _ptp_state.adjust_kernel = adjust_kernel_clock;
    _ptp_running = true;

    Debug::log("[Protocol] PTP Master initialized (sync_period=", sync_period_us, "us, adjust_kernel=", adjust_kernel_clock, ")");

    // Start master thread and receiver thread
    _ptp_master_thread = std::thread(&Protocol::ptp_master_thread_func, this);
    _ptp_receiver_thread = std::thread(&Protocol::ptp_receiver_thread_func, this);
}

template <typename NIC>
void Protocol<NIC>::init_ptp_slave(uint32_t max_drift_us, bool adjust_kernel_clock)
{
    _ptp_state.is_master = false;
    _ptp_state.adjust_kernel = adjust_kernel_clock;
    _ptp_running = true;

    Debug::log("[Protocol] PTP Slave initialized (2-message algorithm, adjust_kernel=", adjust_kernel_clock, ")");

    // Start only receiver thread (slave passively receives 2 messages and calculates offset)
    _ptp_receiver_thread = std::thread(&Protocol::ptp_receiver_thread_func, this);
}

template <typename NIC>
void Protocol<NIC>::stop_ptp()
{
    _ptp_running = false;

    // Acorda receptor bloqueado (sem depender de timeout)
    if (_nic) {
        _nic->interrupt_observers(PROTOCOL_NUMBER);
    } else {
        NIC::interrupt(PROTOCOL_NUMBER);
    }

    if (_ptp_master_thread.joinable()) {
        _ptp_master_thread.join();
    }
    if (_ptp_receiver_thread.joinable()) {
        _ptp_receiver_thread.join();
    }

    Debug::log("[Protocol] PTP stopped");
}

template <typename NIC>
void Protocol<NIC>::ptp_master_thread_func()
{
    Debug::log("[Protocol] PTP Master thread started (2-message algorithm)");

    while (_ptp_running) {
        // Enviar MSG1 (seq=1) com T1
        uint64_t t1 = get_local_timestamp_us();
        PTPMessage msg1(1, _origin, t1);

        uint8_t buffer1[PTPMessage::serialized_size()];
        msg1.serialize(buffer1);

        NIC_Address broadcast{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
        Address broadcast_addr(broadcast, PTP_PORT);
        Address from_addr(_nic ? _nic->address() : NIC::address(), PTP_PORT);

        send_impl(from_addr, broadcast_addr, buffer1, PTPMessage::serialized_size());
        uint64_t t1_copy = t1;  // Copy to avoid binding issues
        Debug::log("[Protocol] PTP: Sent MSG1 T1=", t1_copy);

        // Pequeno delay para garantir ordem das mensagens
        std::this_thread::sleep_for(std::chrono::microseconds(100));

        // Enviar MSG2 (seq=2) com T4
        uint64_t t4 = get_local_timestamp_us();
        PTPMessage msg2(2, _origin, t4);

        uint8_t buffer2[PTPMessage::serialized_size()];
        msg2.serialize(buffer2);

        send_impl(from_addr, broadcast_addr, buffer2, PTPMessage::serialized_size());
        uint64_t t4_copy = t4;  // Copy to avoid binding issues
        Debug::log("[Protocol] PTP: Sent MSG2 T4=", t4_copy);

        // Aguardar próximo período de sincronização
        uint32_t period = _ptp_state.sync_period_us.load();
        std::this_thread::sleep_for(std::chrono::microseconds(period));
    }

    Debug::log("[Protocol] PTP Master thread stopped");
}

template <typename NIC>
void Protocol<NIC>::ptp_receiver_thread_func()
{
    Debug::log("[Protocol] PTP Receiver thread started (2-message algorithm)");

    while (_ptp_running) {
        Address from;
        uint8_t ptp_buffer[PTPMessage::serialized_size() + 16];

        int received = receive_impl(&from, ptp_buffer, sizeof(ptp_buffer), PTP_PORT);

        if (received > 0 && received >= static_cast<int>(PTPMessage::serialized_size())) {
            uint64_t receive_time = get_local_timestamp_us();

            PTPMessage msg;
            msg.deserialize(ptp_buffer);

            // Ignorar nossas próprias mensagens
            if (msg.origin == _origin) {
                continue;
            }

            // SLAVES processam as 2 mensagens
            if (!_ptp_state.is_master) {
                std::lock_guard<std::mutex> lock(_ptp_state.ptp_mutex);

                if (msg.seq_num == 1) {
                    // MSG1 recebida
                    uint64_t t1_ts = msg.timestamp;  // Copy to avoid binding issues
                    _ptp_state.msg1_t1 = t1_ts;  // T1 do master
                    _ptp_state.msg1_t2 = receive_time;   // T2 do slave
                    _ptp_state.msg1_received = true;

                    Debug::log("[Protocol] PTP: Received MSG1, T1=", t1_ts, " T2=", receive_time);

                } else if (msg.seq_num == 2 && _ptp_state.msg1_received) {
                    // MSG2 recebida (só processar se MSG1 já chegou)
                    uint64_t t4_ts = msg.timestamp;  // Copy to avoid binding issues
                    _ptp_state.msg2_t4 = t4_ts;  // T4 do master
                    _ptp_state.msg2_t3 = receive_time;   // T3 do slave

                    Debug::log("[Protocol] PTP: Received MSG2, T4=", t4_ts, " T3=", receive_time);

                    // CALCULAR OFFSET: ((T2-T1) + (T3-T4)) / 2
                    int64_t t1 = static_cast<int64_t>(_ptp_state.msg1_t1);
                    int64_t t2 = static_cast<int64_t>(_ptp_state.msg1_t2);
                    int64_t t4 = static_cast<int64_t>(_ptp_state.msg2_t4);
                    int64_t t3 = static_cast<int64_t>(_ptp_state.msg2_t3);

                    int64_t offset = ((t2 - t1) + (t3 - t4)) / 2;

                    _ptp_state.clock_offset = offset;
                    _ptp_state.last_sync_time = get_local_timestamp_us();
                    _ptp_state.is_synchronized = true;  // Marca como sincronizado

                    // Atualizar métricas
                    update_metrics();

                    // Ajustar kernel clock se habilitado
                    if (_ptp_state.adjust_kernel.load()) {
                        adjust_kernel_clock(offset);
                    }

                    Debug::log("[Protocol] PTP: Offset calculated = ", offset, "us (SYNCHRONIZED)");

                    // Reset para próximo ciclo
                    _ptp_state.msg1_received = false;
                }
            }
        } else if (received == -1) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    Debug::log("[Protocol] PTP Receiver thread stopped");
}

template <typename NIC>
bool Protocol<NIC>::adjust_kernel_clock(int64_t offset_us)
{
    // Usar adjtime() para ajuste gradual (melhor que settimeofday)
    // adjtime() não causa saltos temporais - ajusta gradualmente
    struct timeval delta;
    delta.tv_sec = offset_us / 1000000;
    delta.tv_usec = offset_us % 1000000;

    // Se offset for negativo, precisamos ajustar os sinais
    if (offset_us < 0) {
        delta.tv_sec = -((-offset_us) / 1000000);
        delta.tv_usec = -((-offset_us) % 1000000);
    }

    if (adjtime(&delta, nullptr) == 0) {
        Debug::log("[Protocol] ✅ Kernel clock adjusted by ", offset_us, "us (gradual)");
        return true;
    } else {
        // Provavelmente sem permissões root
        Debug::log("[Protocol] ⚠️  Failed to adjust kernel clock: ", strerror(errno),
                   " (need CAP_SYS_TIME or root)");
        return false;
    }
}

template <typename NIC>
void Protocol<NIC>::update_metrics()
{
    int64_t current_offset = _ptp_state.clock_offset.load();

    // Adicionar ao histórico
    _ptp_state.offset_history.push_back(current_offset);
    if (_ptp_state.offset_history.size() > 100) {
        _ptp_state.offset_history.erase(_ptp_state.offset_history.begin());
    }

    // Calcular jitter (variação entre offsets consecutivos)
    if (_ptp_state.offset_history.size() >= 2) {
        size_t n = _ptp_state.offset_history.size();
        int64_t diff = std::abs(_ptp_state.offset_history[n-1] - _ptp_state.offset_history[n-2]);
        _ptp_state.jitter_us = diff;
    }

    // Calcular drift rate (aproximado, baseado em 10 últimas amostras)
    if (_ptp_state.offset_history.size() >= 10) {
        size_t n = _ptp_state.offset_history.size();
        int64_t delta_offset = _ptp_state.offset_history[n-1] - _ptp_state.offset_history[n-10];
        uint64_t delta_time = 10 * _ptp_state.sync_period_us.load();  // 10 períodos

        if (delta_time > 0) {
            // drift_rate_ppm = (delta_offset / delta_time) * 1000000
            _ptp_state.drift_rate_ppm = (delta_offset * 1000000) / static_cast<int64_t>(delta_time);
        }
    }
}

// ===================================================
// P6: SECURITY AND GROUP MANAGEMENT IMPLEMENTATION
// ===================================================

template <typename NIC>
void Protocol<NIC>::send_join(Quadrant quadrant)
{
    uint64_t now = get_sync_timestamp_us();

    JoinMessage join(_origin, now, quadrant);

    uint8_t buffer[JoinMessage::serialized_size()];
    join.serialize(buffer);

    // Wrap in Message envelope
    Message msg;
    msg.msg_type = MSG_JOIN;
    msg.origin = _origin;
    msg.set_payload(buffer, JoinMessage::serialized_size());

    // Broadcast to RSUs
    NIC_Address broadcast_mac{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
    Address broadcast_addr(broadcast_mac, 0xFF);
    Address from_addr(_nic ? _nic->address_impl() : NIC::address(), 0x01);

    uint8_t send_buf[1500];
    uint16_t size = msg.serialize(send_buf);

    send_impl(from_addr, broadcast_addr, send_buf, size);

    Debug::log("[Protocol] Sent JOIN to quadrant ", quadrant_str(quadrant));
}

template <typename NIC>
void Protocol<NIC>::handle_join(const JoinMessage& join_msg, const Address& sender)
{
    if (!_group_manager.is_leader()) {
        return;  // Only RSUs process JOIN
    }

    Debug::log("[Protocol] Received JOIN from origin=", join_msg.origin,
               " quadrant=", quadrant_str(static_cast<Quadrant>(join_msg.quadrant)));

    // Add member to group
    uint64_t now = get_sync_timestamp_us();
    _group_manager.add_member(join_msg.origin, static_cast<Quadrant>(join_msg.quadrant), now);

    // Send KEY_DISTRIBUTION in response
    send_key_distribution(static_cast<Quadrant>(join_msg.quadrant));
}

template <typename NIC>
void Protocol<NIC>::send_key_distribution(Quadrant quadrant)
{
    uint64_t now = get_sync_timestamp_us();
    uint32_t session_key = _group_manager.get_session_key();

    KeyDistributionMessage key_dist(_origin, now, session_key, quadrant);

    uint8_t buffer[KeyDistributionMessage::serialized_size()];
    key_dist.serialize(buffer);

    // Wrap in Message envelope
    Message msg;
    msg.msg_type = MSG_KEY_DISTRIBUTION;
    msg.origin = _origin;
    msg.set_payload(buffer, KeyDistributionMessage::serialized_size());

    // Broadcast in quadrant
    NIC_Address broadcast_mac{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
    Address broadcast_addr(broadcast_mac, 0xFF);
    Address from_addr(_nic ? _nic->address_impl() : NIC::address(), 0x01);

    uint8_t send_buf[1500];
    uint16_t size = msg.serialize(send_buf);

    send_impl(from_addr, broadcast_addr, send_buf, size);

    Debug::log("[Protocol] Sent KEY_DISTRIBUTION for quadrant ", quadrant_str(quadrant),
               " session_key=0x", std::hex, session_key, std::dec);
}

template <typename NIC>
void Protocol<NIC>::handle_key_distribution(const KeyDistributionMessage& key_msg)
{
    Debug::log("[Protocol] Received KEY_DISTRIBUTION from RSU origin=", key_msg.origin,
               " quadrant=", quadrant_str(static_cast<Quadrant>(key_msg.quadrant)),
               " session_key=0x", std::hex, key_msg.session_key, std::dec);

    // Store session key in GroupManager
    _group_manager.set_session_key(key_msg.session_key);

    Debug::log("[Protocol] Authenticated in quadrant ", quadrant_str(static_cast<Quadrant>(key_msg.quadrant)));
}

template <typename NIC>
void Protocol<NIC>::init_member_timeout_thread()
{
    if (!_group_manager.is_leader()) {
        Debug::log("[Protocol] Not RSU, skipping member timeout thread");
        return;
    }

    _timeout_running = true;
    _member_timeout_thread = std::thread(&Protocol::member_timeout_thread_func, this);
    Debug::log("[Protocol] Started member timeout thread");
}

template <typename NIC>
void Protocol<NIC>::stop_member_timeout_thread()
{
    _timeout_running = false;

    if (_member_timeout_thread.joinable()) {
        _member_timeout_thread.join();
    }

    Debug::log("[Protocol] Member timeout thread stopped");
}

template <typename NIC>
void Protocol<NIC>::member_timeout_thread_func()
{
    Debug::log("[Protocol] Member timeout thread started (RSU)");

    while (_timeout_running) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        if (!_timeout_running) break;

        uint64_t now = get_sync_timestamp_us();
        _group_manager.check_timeouts(now);
    }

    Debug::log("[Protocol] Member timeout thread stopped");
}

