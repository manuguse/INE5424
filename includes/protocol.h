#pragma once

#include <cstdint>
#include <cstring>
#include <atomic>
#include <thread>
#include <mutex>
#include <chrono>
#include <vector>
#include <cmath>
#include <sys/time.h>
#include <iomanip>
#include "debug.h"
#include "observer.h"
#include "ipc.h"
#include "rsu.h"

template <typename NIC>
class Protocol : private NIC::Observer
{
public:
    using NIC_Address = typename NIC::Address;
    using Protocol_Number = typename NIC::ProtocolType;
    using BufferType = typename NIC::BufferT;
    using ObserverBase = typename NIC::Observer;

    // ===================================================
    // MESSAGE TYPES
    // ===================================================
        enum MsgType : uint8_t {
        MSG_RESPONSE     = 0x00,
        MSG_INTEREST     = 0x01,
        MSG_PTP          = 0x02,
        MSG_KEYDIST      = 0x03,
        MSG_JOIN         = 0x04,
        MSG_SHUTDOWN     = 0xFF
    };

    // ===================================================
    // ADDRESS SYSTEM: Physical Address + Virtual Port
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
    // PROTOCOL HEADER (8 bytes)
    // ===================================================
    struct Header {
        std::uint16_t src_port;     // Source virtual port
        std::uint16_t dst_port;     // Destination virtual port
        std::uint16_t size;         // Payload size
        std::uint8_t  quadrant;     // Sender's quadrant (1-4, or 0=NONE)
        std::uint8_t  msg_type;     // Message type (MsgType enum)

        Header() : src_port(0), dst_port(0), size(0), quadrant(0), msg_type(MSG_RESPONSE) {}

        Header(std::uint16_t sp, std::uint16_t dp, std::uint16_t sz, std::uint8_t quad = 0, MsgType type = MSG_RESPONSE)
            : src_port(sp), dst_port(dp), size(sz), quadrant(quad), msg_type(type) {}
    } __attribute__((packed));

    // ===================================================
    // CONSTANTS
    // ===================================================
    static constexpr unsigned int MTU = NIC::MTU - sizeof(Header);
    static constexpr Protocol_Number PROTOCOL_NUMBER = 0x88B5; // Test protocol

    // ===================================================
    // CONSTRUCTOR / DESTRUCTOR
    // ===================================================

    // Construtor para Carro
    Protocol(NIC* nic, uint32_t origin = 0)
        : _nic(nic)
        , _local_port(1)
        , _origin(origin)
        , _is_rsu(false)
    {
        Debug::log("[Protocol] Car initialized with origin=", origin);
        if (_nic) {
            attach_impl();
        }
    }

    // Construtor para RSU (requer ponteiro RSU e ptp_interval)
    Protocol(NIC* nic, RSU* rsu, uint32_t ptp_interval_ms)
        : _nic(nic)
        , _local_port(1)
        , _origin(rsu ? rsu->get_origin() : 0)
        , _is_rsu(true)
        , _rsu(rsu)
        , _rsu_ptp_interval_ms(ptp_interval_ms)
    {
        Debug::log("[Protocol/RSU] Initialized with origin=", _origin,
                   " session_key=0x", std::hex, (rsu ? rsu->get_session_key() : 0), std::dec,
                   " ptp_interval=", ptp_interval_ms, "ms");
        if (_nic) {
            attach_impl();
        }
    }

    // ===================================================
    // COMMUNICATION METHODS
    // ===================================================
    int send(const Address& from, const Address& to, const void* data, unsigned int size, MsgType msg_type)
    {
        // Validate payload size against protocol MTU
        if (size > MTU) {
            Debug::log("[Protocol] send(): size ", size, " > MTU ", MTU);
            return -1;
        }

        // Monta header do protocolo com portas virtuais
        std::uint8_t my_quadrant = _nic->get_quadrant();
        Header header(static_cast<std::uint16_t>(from.port),
                    static_cast<std::uint16_t>(to.port),
                    static_cast<std::uint16_t>(size),
                    my_quadrant,
                    msg_type);

        // Monta payload: Header + Data
        unsigned int total_size = sizeof(Header) + size;
        std::uint8_t payload[total_size];

        std::memcpy(payload, &header, sizeof(Header));
        if (size > 0) {
            std::memcpy(payload + sizeof(Header), data, size);
        }

        Debug::log("[Protocol] SEND src_port=", static_cast<uint16_t>(header.src_port),
                " dst_port=", static_cast<uint16_t>(header.dst_port),
                " quadrant=", quadrant_str(static_cast<Quadrant>(my_quadrant)),
                " msg_type=", static_cast<int>(msg_type), " size=", size);

        int sent = _nic->send(from.paddr, to.paddr, PROTOCOL_NUMBER, payload, total_size);
        Debug::log("[Protocol] SEND result bytes=", sent);
        return sent;
    }

    int receive(Address* from, void* data, unsigned int size, unsigned int local_port)
    {
        BufferType* buf = ObserverBase::updated();
        if (!buf) {
            return -1;
        }

        NIC_Address src_mac, dst_mac;
        std::uint8_t frame_payload[1500];

        int frame_size = _nic->receive(buf, &src_mac, &dst_mac, frame_payload, sizeof(frame_payload));

        if (frame_size < static_cast<int>(sizeof(Header))) {
            Debug::log("[Protocol] receive(): frame too small");
            _nic->free(buf);
            return -1;
        }

        Header header;
        std::memcpy(&header, frame_payload, sizeof(Header));

        unsigned int payload_size = header.size;
        if (payload_size > size) {
            payload_size = size;
        }

        if (payload_size > 0) {
            std::memcpy(data, frame_payload + sizeof(Header), payload_size);
        }

        if (from) {
            from->paddr = src_mac;
            from->port = header.src_port;
        }

        Debug::log("[Protocol] DELIVER src_port=", static_cast<uint16_t>(header.src_port),
                " dst_port=", static_cast<uint16_t>(header.dst_port), " payload_size=", payload_size);

        _nic->free(buf);
        return static_cast<int>(payload_size);
    }

    void attach_impl()
    {
        _nic->attach(static_cast<typename NIC::Observer*>(this), PROTOCOL_NUMBER);
        Debug::log("[Protocol] Attached to NIC for protocol 0x",
                std::hex, PROTOCOL_NUMBER, std::dec);
    }

    void detach_impl()
    {
        _nic->detach(static_cast<typename NIC::Observer*>(this), PROTOCOL_NUMBER);
    }

    // ===================================================
    // PTP (Precision Time Protocol) - SLAVE SIDE
    // ===================================================
    // PTP Master é responsabilidade da RSU
    // Protocol apenas processa mensagens PTP recebidas no receive()

    uint64_t get_sync_timestamp_us() const {
        uint64_t local_time = get_local_timestamp_us();
        int64_t offset = _ptp_state.clock_offset.load();
        return local_time + offset;
    }

    int64_t get_clock_offset() const {
        return _ptp_state.clock_offset.load();
    }

    bool is_synchronized() const {
        return _ptp_state.is_synchronized.load();
    }

    // ===================================================
    // COMMUNICATION THREADS (RSU or Car based on _is_rsu)
    // ===================================================

    void init_comm_threads()
    {
        Debug::log("[Protocol::init_comm_threads] Starting threads (is_rsu=", _is_rsu, ")");

        if (_is_rsu) {
            // RSU: usa threads de RSU
            _receiver_running = true;
            _receiver_thread = std::thread(&Protocol::rsu_receiver_thread_func, this);
            _sender_thread = std::thread(&Protocol::rsu_sender_thread_func, this);
        } else {
            // Car: usa threads de IPC
            Debug::log("[Protocol::init_comm_threads] Initializing IPC shared memory");
            IPC::initialize();

            // Sync current quadrant from NIC (important for JOIN messages)
            _current_quadrant = _nic->get_quadrant();
            Debug::log("[Protocol::init_comm_threads] Car initial quadrant=", quadrant_str(_current_quadrant));

            _ipc_running = true;
            _ipc_to_network_thread = std::thread(&Protocol::ipc_to_network_thread_func, this);
            _network_to_ipc_thread = std::thread(&Protocol::network_to_ipc_thread_func, this);
        }
    }

    void stop_comm_threads()
    {
        Debug::log("[Protocol::stop_comm_threads] Stopping threads");

        _nic->interrupt_observers(PROTOCOL_NUMBER);

        if (_is_rsu) {
            _receiver_running = false;

            if (_receiver_thread.joinable()) {
                _receiver_thread.join();
            }
            if (_sender_thread.joinable()) {
                _sender_thread.join();
            }
        } else {
            _ipc_running = false;

            if (_ipc_to_network_thread.joinable()) {
                _ipc_to_network_thread.join();
            }
            if (_network_to_ipc_thread.joinable()) {
                _network_to_ipc_thread.join();
            }

            IPC::cleanup();
        }
    }

    // ===================================================
    // SESSION KEY (recebida da RSU)
    // ===================================================

    /**
     * Recebe e armazena session_key da RSU
     * Chamado quando recebe MSG_KEYDIST
     * TODO: Distribuir para Components via IPC
     */
    void receive_session_key(uint32_t session_key, Quadrant quadrant) {
        _session_key = session_key;
        Debug::log("[Protocol] Received session_key=0x",
                   std::hex, session_key, std::dec,
                   " from quadrant ", quadrant_str(quadrant));
    }

    uint32_t get_session_key() const { return _session_key; }

private:
    // ===================================================
    // HELPER METHODS
    // ===================================================

    uint64_t get_local_timestamp_us() const {
        // Usa steady_clock para consistência com Component e IPC
        // steady_clock é monotônico e melhor para medir intervalos
        auto now = std::chrono::steady_clock::now();
        auto duration = now.time_since_epoch();
        return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
    }

    // ===================================================
    // IPC PRIVATE METHODS
    // ===================================================

    void ipc_to_network_thread_func()
    {
        Debug::log("[Protocol::ipc_to_network_thread_func] IPC→Network thread started");

        while (_ipc_running) {
            uint16_t src_port, dst_port;
            uint8_t buffer[IPC::MTU];

            // Bloqueia até mensagem chegar (via ring buffer Components→Gateway)
            int bytes = IPC::gateway_receive(&src_port, &dst_port, buffer, IPC::MTU);

            if (bytes > 0 && _ipc_running) {
                // Só envia para rede se estiver sincronizado e no grupo
                if (!_is_synced.load() || !_has_group.load()) {
                    Debug::log("[Protocol::ipc_to_network_thread_func] Blocked (not synced/in group)");
                    continue;
                }

                Debug::log("[Protocol::ipc_to_network_thread_func] Received ", bytes, " bytes from port ", src_port);

                NIC_Address self_mac = _nic->address();
                Address from(self_mac, static_cast<unsigned int>(src_port));

                Address to;
                if (dst_port == 0xFF || dst_port == 255 || dst_port == 0xFFFF) {
                    NIC_Address broadcast_mac{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
                    to = Address(broadcast_mac, 0xFF);
                } else {
                    to = Address(self_mac, static_cast<unsigned int>(dst_port));
                }

                int sent = this->send(from, to, buffer, static_cast<unsigned int>(bytes), MSG_RESPONSE);
                Debug::log("[Protocol::ipc_to_network_thread_func] Sent to network: ", sent, " bytes");
            }
        }

        Debug::log("[Protocol::ipc_to_network_thread_func] IPC→Network thread stopped");
    }

    void network_to_ipc_thread_func()
    {
        Debug::log("[Protocol::network_to_ipc_thread_func] Network→IPC thread started");

        while (_ipc_running) {
            BufferType* buf = ObserverBase::updated();
            if (!buf) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }

            NIC_Address src_mac, dst_mac;
            std::uint8_t frame_payload[1500];

            int frame_size = _nic->receive(buf, &src_mac, &dst_mac, frame_payload, sizeof(frame_payload));

            // Checa se houve troca de quadrante (antes de liberar buffer)
            if (buf->quadrant_changed) {
                handle_quadrant_change(buf->new_quadrant);
            }

            _nic->free(buf);

            if (frame_size < static_cast<int>(sizeof(Header))) {
                Debug::log("[Protocol::network_to_ipc_thread_func] Frame too small, ignoring");
                continue;
            }

            Header header;
            std::memcpy(&header, frame_payload, sizeof(Header));

            Debug::log("[Protocol] RECV src_port=", static_cast<uint16_t>(header.src_port),
                       " dst_port=", static_cast<uint16_t>(header.dst_port),
                       " quadrant=", quadrant_str(static_cast<Quadrant>(header.quadrant)),
                       " msg_type=", static_cast<int>(header.msg_type));

            unsigned int payload_size = header.size;
            unsigned int available = static_cast<unsigned int>(frame_size - sizeof(Header));
            if (payload_size > available) {
                payload_size = available;
            }

            uint8_t* payload = frame_payload + sizeof(Header);
            MsgType msg_type = static_cast<MsgType>(header.msg_type);

            switch (msg_type) {
                case MSG_PTP: {
                    // PTP precisa de 2 mensagens para calcular offset
                    // Msg1: T1 (master), T2 (slave)
                    // Msg2: T3 (master), T4 (slave)
                    // offset = ((T2 - T1) + (T4 - T3)) / 2
                    if (payload_size >= sizeof(uint64_t)) {
                        uint64_t t_master;
                        std::memcpy(&t_master, payload, sizeof(uint64_t));
                        uint64_t t_slave = get_local_timestamp_us();

                        if (!_ptp_state.has_first_msg.load()) {
                            // Primeira mensagem: armazena T1 e T2
                            _ptp_state.t1 = t_master;
                            _ptp_state.t2 = t_slave;
                            _ptp_state.has_first_msg.store(true);
                            Debug::log("[Protocol] PTP msg1: T1=", t_master, " T2=", t_slave);
                        } else {
                            // Segunda mensagem: T3 e T4, calcula offset
                            uint64_t t3 = t_master;
                            uint64_t t4 = t_slave;

                            // offset = ((T2 - T1) + (T4 - T3)) / 2
                            int64_t diff1 = static_cast<int64_t>(_ptp_state.t2) - static_cast<int64_t>(_ptp_state.t1);
                            int64_t diff2 = static_cast<int64_t>(t4) - static_cast<int64_t>(t3);
                            int64_t offset = (diff1 + diff2) / 2;

                            _ptp_state.clock_offset.store(offset);
                            _ptp_state.is_synchronized.store(true);
                            _ptp_state.has_first_msg.store(false);  // Reset para próximo ciclo
                            _is_synced.store(true);

                            Debug::log("[Protocol] PTP msg2: T3=", t3, " T4=", t4, " offset=", offset, "us");

                            // Encaminha offset para Components via IPC (MSG_PTP)
                            // Payload: int64_t offset
                            uint8_t ptp_ipc_buffer[32];
                            uint16_t ptp_off = 0;

                            uint8_t ptp_msg_type = static_cast<uint8_t>(MSG_PTP);
                            std::memcpy(ptp_ipc_buffer + ptp_off, &ptp_msg_type, sizeof(ptp_msg_type));
                            ptp_off += sizeof(ptp_msg_type);

                            uint64_t ptp_ts = get_local_timestamp_us();
                            std::memcpy(ptp_ipc_buffer + ptp_off, &ptp_ts, sizeof(ptp_ts));
                            ptp_off += static_cast<uint16_t>(sizeof(ptp_ts));

                            uint16_t ptp_data_type = 0;
                            std::memcpy(ptp_ipc_buffer + ptp_off, &ptp_data_type, sizeof(ptp_data_type));
                            ptp_off += sizeof(ptp_data_type);

                            uint32_t ptp_period = 0;
                            std::memcpy(ptp_ipc_buffer + ptp_off, &ptp_period, sizeof(ptp_period));
                            ptp_off += sizeof(ptp_period);

                            // session_key = 0 for PTP (not relevant)
                            uint32_t ptp_session_key = 0;
                            std::memcpy(ptp_ipc_buffer + ptp_off, &ptp_session_key, sizeof(ptp_session_key));
                            ptp_off += static_cast<uint16_t>(sizeof(ptp_session_key));

                            // Payload: the offset itself (int64_t)
                            std::memcpy(ptp_ipc_buffer + ptp_off, &offset, sizeof(offset));
                            ptp_off += static_cast<uint16_t>(sizeof(offset));

                            IPC::gateway_send(0, 0xFF, ptp_ipc_buffer, ptp_off, MSG_PTP);
                            Debug::log("[Protocol] Sent PTP offset=", offset, "us to Components via IPC");

                            // Se sincronizou mas ainda não está no grupo, envia JOIN
                            if (!_has_group.load()) {
                                send_join();
                            }
                        }
                    }
                    break;
                }

                case MSG_KEYDIST: {
                    if (payload_size >= sizeof(uint32_t)) {
                        uint32_t session_key;
                        std::memcpy(&session_key, payload, sizeof(uint32_t));
                        _session_key = session_key;
                        _has_group.store(true);

                        Debug::log("[Protocol] Received KEYDIST session_key=0x",
                                   std::hex, session_key, std::dec);

                        uint8_t ipc_buffer[IPC::MTU];
                        uint16_t off = 0;

                        uint8_t ipc_msg_type = static_cast<uint8_t>(MSG_KEYDIST);
                        std::memcpy(ipc_buffer + off, &ipc_msg_type, sizeof(ipc_msg_type));
                        off += sizeof(ipc_msg_type);

                        uint64_t ts = get_local_timestamp_us();
                        std::memcpy(ipc_buffer + off, &ts, sizeof(ts));
                        off += static_cast<uint16_t>(sizeof(ts));

                        uint16_t data_type = 0;
                        std::memcpy(ipc_buffer + off, &data_type, sizeof(data_type));
                        off += sizeof(data_type);

                        uint32_t period = 0;
                        std::memcpy(ipc_buffer + off, &period, sizeof(period));
                        off += sizeof(period);

                        std::memcpy(ipc_buffer + off, &session_key, sizeof(session_key));
                        off += static_cast<uint16_t>(sizeof(session_key));

                        IPC::gateway_send(header.src_port, header.dst_port, ipc_buffer, off, MSG_KEYDIST);
                    }
                    break;
                }

                case MSG_RESPONSE:
                case MSG_INTEREST:
                    // Só encaminha para IPC se estiver sincronizado e no grupo
                    if (_is_synced.load() && _has_group.load()) {
                        if (payload_size > IPC::MTU) payload_size = IPC::MTU;
                        IPC::gateway_send(header.src_port, header.dst_port, payload, payload_size, msg_type);
                        Debug::log("[Protocol] Forwarded to IPC dst_port=", static_cast<uint16_t>(header.dst_port));
                    } else {
                        Debug::log("[Protocol] Blocked (not synced/in group)");
                    }
                    break;

                case MSG_JOIN:
                    // Carro não processa JOIN (é a RSU que processa)
                    Debug::log("[Protocol] Ignoring MSG_JOIN (RSU responsibility)");
                    break;

                case MSG_SHUTDOWN:
                    Debug::log("[Protocol] Received SHUTDOWN");
                    _is_synced.store(false);
                    _has_group.store(false);
                    break;

                default:
                    Debug::log("[Protocol] Unknown msg_type=", header.msg_type);
                    break;
            }
        }

        Debug::log("[Protocol::network_to_ipc_thread_func] Network→IPC thread stopped");
    }

    // ===================================================
    // RSU THREAD FUNCTIONS
    // ===================================================

    void rsu_receiver_thread_func()
    {
        Debug::log("[Protocol::rsu_receiver_thread_func] RSU receiver thread started");

        while (_receiver_running) {
            BufferType* buf = ObserverBase::updated();
            if (!buf) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }

            NIC_Address src_mac, dst_mac;
            std::uint8_t frame_payload[1500];

            int frame_size = _nic->receive(buf, &src_mac, &dst_mac, frame_payload, sizeof(frame_payload));
            _nic->free(buf);

            if (frame_size < static_cast<int>(sizeof(Header))) {
                continue;
            }

            Header header;
            std::memcpy(&header, frame_payload, sizeof(Header));

            Debug::log("[Protocol/RSU] RECV src_port=", static_cast<uint16_t>(header.src_port),
                       " dst_port=", static_cast<uint16_t>(header.dst_port),
                       " quadrant=", quadrant_str(static_cast<Quadrant>(header.quadrant)),
                       " msg_type=", static_cast<int>(header.msg_type));

            MsgType msg_type = static_cast<MsgType>(header.msg_type);
            uint64_t now = get_local_timestamp_us();
            unsigned int payload_size = header.size;
            uint8_t* payload = frame_payload + sizeof(Header);

            switch (msg_type) {
                case MSG_PTP: {
                    // RSU Slave (origin != 0) processa PTP do Master (origin == 0)
                    // Usado na fase de sincronização entre RSUs
                    if (_origin != 0 && payload_size >= sizeof(uint64_t)) {
                        uint64_t t_master;
                        std::memcpy(&t_master, payload, sizeof(uint64_t));
                        uint64_t t_slave = now;

                        if (!_ptp_state.has_first_msg.load()) {
                            _ptp_state.t1 = t_master;
                            _ptp_state.t2 = t_slave;
                            _ptp_state.has_first_msg.store(true);
                            Debug::log("[Protocol/RSU] PTP msg1: T1=", t_master, " T2=", t_slave);
                        } else {
                            uint64_t t3 = t_master;
                            uint64_t t4 = t_slave;

                            int64_t diff1 = static_cast<int64_t>(_ptp_state.t2) - static_cast<int64_t>(_ptp_state.t1);
                            int64_t diff2 = static_cast<int64_t>(t4) - static_cast<int64_t>(t3);
                            int64_t offset = (diff1 + diff2) / 2;

                            _ptp_state.clock_offset.store(offset);
                            _ptp_state.is_synchronized.store(true);
                            _ptp_state.has_first_msg.store(false);

                            Debug::log("[Protocol/RSU] PTP msg2: T3=", t3, " T4=", t4,
                                       " offset=", offset, "us - RSU SYNCHRONIZED");
                        }
                    }
                    break;
                }

                case MSG_JOIN: {
                    Debug::log("[Protocol/RSU] Received JOIN from quadrant=", static_cast<int>(header.quadrant));

                    if (_rsu) {
                        Quadrant sender_quad = static_cast<Quadrant>(header.quadrant);
                        _rsu->add_member(src_mac.bytes.data(), sender_quad, now);
                        rsu_send_keydist(src_mac);
                    }
                    break;
                }

                case MSG_RESPONSE:
                case MSG_INTEREST:
                    if (_rsu) {
                        _rsu->update_member(src_mac.bytes.data(), now);
                    }
                    Debug::log("[Protocol/RSU] Received data msg_type=", static_cast<int>(msg_type));
                    break;

                default:
                    break;
            }
        }

        Debug::log("[Protocol::rsu_receiver_thread_func] RSU receiver thread stopped");
    }

    void rsu_sender_thread_func()
    {
        Debug::log("[Protocol::rsu_sender_thread_func] RSU sender thread started");

        uint64_t last_ptp_time = 0;
        uint64_t last_timeout_check = 0;

        while (_receiver_running) {
            uint64_t now = get_local_timestamp_us();

            // Envia PTP periodicamente (2 mensagens)
            uint64_t elapsed_ptp = (now - last_ptp_time) / 1000;  // ms
            if (elapsed_ptp >= _rsu_ptp_interval_ms) {
                rsu_send_ptp();
                last_ptp_time = now;
            }

            // Checa timeouts a cada segundo
            uint64_t elapsed_timeout = (now - last_timeout_check) / 1000000;  // segundos
            if (elapsed_timeout >= 1 && _rsu) {
                _rsu->check_timeouts(now);
                last_timeout_check = now;
            }

            // Sleep curto para não consumir CPU
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        Debug::log("[Protocol::rsu_sender_thread_func] RSU sender thread stopped");
    }

    void rsu_send_ptp()
    {
        // PTP: envia 2 mensagens com timestamps
        // Msg1: T1 (master timestamp)
        // Msg2: T3 (master timestamp)
        // Carro calcula offset usando T1, T2 (recepção msg1), T3, T4 (recepção msg2)
        //
        // RSU0 (origin=0): usa tempo local (é referência absoluta)
        // RSU1-3 (origin!=0): usa tempo sincronizado (já corrigido com offset de RSU0)

        NIC_Address self_mac = _nic->address();
        NIC_Address broadcast_mac{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

        Address from(self_mac, 0);
        Address to(broadcast_mac, 0xFF);

        // Msg1: T1 (usa tempo sincronizado se RSU slave, senão tempo local)
        uint64_t t1 = (_origin == 0) ? get_local_timestamp_us() : get_sync_timestamp_us();
        this->send(from, to, &t1, sizeof(t1), MSG_PTP);

        // Pequeno delay entre mensagens
        std::this_thread::sleep_for(std::chrono::milliseconds(10));

        // Msg2: T3
        uint64_t t3 = (_origin == 0) ? get_local_timestamp_us() : get_sync_timestamp_us();
        this->send(from, to, &t3, sizeof(t3), MSG_PTP);

        Debug::log("[Protocol/RSU] Sent PTP T1=", t1, " T3=", t3,
                   (_origin == 0) ? " (MASTER)" : " (synced)");
    }

    void rsu_send_keydist(const NIC_Address& target_mac)
    {
        if (!_rsu) return;

        NIC_Address self_mac = _nic->address();
        Address from(self_mac, 0);
        Address to(target_mac, 0);

        uint32_t session_key = _rsu->get_session_key();

        Header header(static_cast<std::uint16_t>(from.port),
                      static_cast<std::uint16_t>(to.port),
                      static_cast<std::uint16_t>(sizeof(session_key)),
                      static_cast<std::uint8_t>(_rsu->get_quadrant()),
                      MSG_KEYDIST);

        unsigned int total_size = sizeof(Header) + sizeof(session_key);
        std::uint8_t payload[sizeof(Header) + sizeof(session_key)];
        std::memcpy(payload, &header, sizeof(Header));
        std::memcpy(payload + sizeof(Header), &session_key, sizeof(session_key));

        _nic->send(from.paddr, to.paddr, PROTOCOL_NUMBER, payload, total_size);

        Debug::log("[Protocol/RSU] Sent KEYDIST to ",
                   static_cast<int>(target_mac.bytes[0]), ":",
                   static_cast<int>(target_mac.bytes[1]), ":",
                   static_cast<int>(target_mac.bytes[2]), ":",
                   static_cast<int>(target_mac.bytes[3]), ":",
                   static_cast<int>(target_mac.bytes[4]), ":",
                   static_cast<int>(target_mac.bytes[5]),
                   " session_key=0x", std::hex, session_key, std::dec);
    }

    // ===================================================
    // QUADRANT CHANGE HANDLING
    // ===================================================

    void handle_quadrant_change(Quadrant new_quadrant)
    {
        // NIC já garante que só notifica quando realmente mudou
        Debug::log("[Protocol] Quadrant change: ", quadrant_str(_current_quadrant),
                   " -> ", quadrant_str(new_quadrant));

        // Bloqueia comunicação
        _is_synced.store(false);
        _has_group.store(false);

        // Reset PTP state para nova RSU
        _ptp_state.has_first_msg.store(false);
        _ptp_state.is_synchronized.store(false);

        // Atualiza quadrante atual
        _current_quadrant = new_quadrant;

        // Aguarda PTP da nova RSU (processado no switch)
        // Após 2 msgs PTP, MSG_PTP handler envia JOIN automaticamente
    }

    void send_join()
    {
        // Usa this->send() EXATAMENTE igual ao PTP (com payload de 8 bytes)
        Quadrant current_quad = _nic->get_quadrant();
        _current_quadrant = current_quad;  // Atualiza cache

        Debug::log("[Protocol] Sending JOIN to quadrant ", quadrant_str(current_quad));

        NIC_Address self_mac = _nic->address();
        NIC_Address broadcast_mac{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

        Address from(self_mac, 0);
        Address to(broadcast_mac, 0xFF);

        // Payload de 8 bytes igual ao PTP (envia origin como identificação)
        uint64_t join_payload = _origin;
        int result = this->send(from, to, &join_payload, sizeof(join_payload), MSG_JOIN);

        Debug::log("[Protocol] JOIN sent via Protocol::send() result=", result,
                   " quadrant=", quadrant_str(current_quad),
                   " origin=", _origin);
    }

    // ===================================================
    // PTP STATE (apenas para slave - recebe offset do master)
    // ===================================================
    struct PTPState {
        std::atomic<int64_t> clock_offset{0};      // Offset to add to local time
        std::atomic<bool> is_synchronized{false};  // True after receiving sync from RSU
        std::atomic<bool> has_first_msg{false};    // True after receiving first PTP msg
        uint64_t t1{0};                            // Master timestamp from first msg
        uint64_t t2{0};                            // Slave timestamp when first msg received

        PTPState() = default;
    };

private:
    NIC* _nic;
    unsigned int _local_port;
    uint32_t _origin;

    // PTP state (slave only - receives sync from RSU)
    PTPState _ptp_state;

    // Session key (received from RSU)
    uint32_t _session_key{0};

    // RSU threads
    std::thread _receiver_thread;
    std::thread _sender_thread;
    std::atomic<bool> _receiver_running{false};

    // IPC state and threads (Car only)
    std::thread _ipc_to_network_thread;
    std::thread _network_to_ipc_thread;
    std::atomic<bool> _ipc_running{false};

    // Sync/Group flags (car must be synced and in group before sending)
    std::atomic<bool> _is_synced{false};
    std::atomic<bool> _has_group{false};

    // RSU mode
    bool _is_rsu;

    // Current quadrant (Car only - for detecting quadrant changes)
    Quadrant _current_quadrant{QUADRANT_NONE};

    // RSU-specific members
    RSU* _rsu{nullptr};                  // Ponteiro para classe RSU (member management, keys, etc)
    uint32_t _rsu_ptp_interval_ms{1000}; // Intervalo entre envios de PTP
};
