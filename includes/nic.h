#pragma once

#include <iostream>
#include <cstring>
#include <atomic>
#include <mutex>

#include "ethernet.h"
#include "observer.h"  // Conditional_Data_Observer / Conditionally_Data_Observed
#include "debug.h"
#include "sniffer.h"
#include "group_manager.h"  // P6: Para enum Quadrant

// Buffer simples de Frame, como na API
template<typename T>
struct Buffer {
    T data;
};

// NIC com duas engines: RawEngine (remoto) e SharedEngine (local)
template <typename RawEngine, typename SharedEngine>
class NIC
    : public Ethernet
    , public Conditionally_Data_Observed<Buffer<Ethernet::Frame>, Ethernet::Protocol>
{
public:
    static constexpr unsigned int MTU = Ethernet::PAYLOAD_MTU;

    // Ring Buffer constants
    static constexpr unsigned int BUFFER_SIZE = 32;  // Potência de 2 para otimização
    static constexpr unsigned int SEND_BUFFERS = 16;
    static constexpr unsigned int RECEIVE_BUFFERS = 16;

    using Address         = Ethernet::Address;
    using Protocol_Number = Ethernet::Protocol;
    using Frame           = Ethernet::Frame;
    using BufferType      = Buffer<Frame>;

    using ObservedBase = Conditionally_Data_Observed<BufferType, Protocol_Number>;
    using Observer     = Conditional_Data_Observer<BufferType, Protocol_Number>;

    // Singleton pattern - shared NIC per VM/process family
    // Keeps one NIC instance backed by one RawEngine and one SharedEngine
    static NIC& instance()
    {
        // Default MAC for singleton engines (car VM id + specialization)
        // Alinha com os testes: VM ID = AA:BB:CC:DD:00, especialização = 01
        static const Address singleton_mac{std::array<uint8_t, 6>{{0xAA, 0xBB, 0xCC, 0xDD, 0x00, 0x01}}};
        static RawEngine _raw_engine(singleton_mac);
        static SharedEngine _shared_engine(singleton_mac);
        static NIC _instance(_raw_engine, _shared_engine);
        return _instance;
    }


    // tipos úteis pra fora
    using ProtocolType = Protocol_Number;
    using BufferT      = BufferType;

    // ===================================================
    // STATIC API (Singleton pattern)
    // ===================================================
    static bool open()
    {
        return instance().open_impl();
    }

    static void close()
    {
        instance().close_impl();
    }

    static int send(Address src, Address dst, Protocol_Number prot, const void* data, unsigned int size)
    {
        return instance().send_impl(src, dst, prot, data, size);
    }

    static int receive(BufferType* buf, Address* src, Address* dst, void* data, unsigned int size)
    {
        return instance().receive_impl(buf, src, dst, data, size);
    }

    static void free(BufferType* buf)
    {
        instance().free_impl(buf);
    }

    static const Address& address()
    {
        return instance().address_impl();
    }

    static void attach(Observer* observer, Protocol_Number prot)
    {
        instance().ObservedBase::attach(observer, prot);
    }

    // Métodos para acesso às engines (apenas para testes)
    static RawEngine& raw_engine() { return instance()._raw; }
    static SharedEngine& shared_engine() { return instance()._shared; }

    static void detach(Observer* observer, Protocol_Number prot)
    {
        instance().ObservedBase::detach(observer, prot);
    }

    // Interrompe observers anexados a um protocolo específico, acordando waits
    static void interrupt(Protocol_Number prot)
    {
        instance().interrupt_observers(prot);
    }

public:
    // Constructor for process-specific instances
    // P6: Adicionado is_rsu e initial_quadrant
    NIC(RawEngine& raw_engine, SharedEngine& shared_engine, bool is_rsu = false, Quadrant initial_quadrant = QUADRANT_NONE)
        : _raw(raw_engine)
        , _shared(shared_engine)
        , _head(0)
        , _tail(0)
        , _is_rsu(is_rsu)
        , _current_quadrant(initial_quadrant)
    {
        // Pega MAC da interface de rede (via raw engine)
        _mac = _raw.get_network_mac();
        std::cout << "[NIC] Initialized with MAC: " << mac_to_str(_mac)
                  << " is_rsu=" << _is_rsu
                  << " quadrant=" << quadrant_str(_current_quadrant) << std::endl;

        // registra callbacks de RX nas engines
        _raw.set_rx_callback(
            [this](const Frame& f) { this->on_frame_from_raw(f); });

        _shared.set_rx_callback(
            [this](const Frame& f) { this->on_frame_from_shared(f); });
    }

    // Public access to implementation methods for instance use

    // -------------------------------------
    // IMPLEMENTATION METHODS (can be called directly on instances)
    // -------------------------------------
    bool open_impl()
    {
        bool ok_raw    = _raw.open();
        bool ok_shared = _shared.open();
        return ok_raw && ok_shared;
    }

    void close_impl()
    {
        _raw.close();
        _shared.close();
    }

    // Acorda observers do protocolo informado com um evento nulo
    void interrupt_observers(Protocol_Number prot)
    {
        // Notifica apenas os observers interessados nesse protocolo
        ObservedBase::notify(prot, /*d=*/nullptr);
    }

    int send_impl(Address src, Address dst, Protocol_Number prot, const void* data, unsigned int size)
    {
        Debug::log("[NIC] SEND src=", mac_to_str(src), " dst=", mac_to_str(dst),
                   " prot=0x", std::hex, prot, std::dec, " size=", size);
        if (size > MTU) {
            Debug::log("[NIC] send(): size ", size, " > MTU ", MTU);
            return -1;
        }

        // Cria frame internamente
        Frame frame;
        Ethernet::to_bytes(dst, frame.dst);
        Ethernet::to_bytes(src, frame.src);  // ✅ Agora usa o src do parâmetro
        frame.ethertype = prot;
        frame.set_payload(data, static_cast<uint16_t>(size));

        int result = 0;

        // Roteamento baseado no destino e origem
        if (std::memcmp(src.bytes.data(), dst.bytes.data(), 6) == 0) {
            // Loopback: src == dst
            result = _shared.send(frame);
        } else if (is_broadcast(dst)) {
            // Broadcast: send through BOTH engines (intra-VM and inter-VM)
            int shared_result = _shared.send(frame);
            int raw_result = _raw.send(frame);
            // Sniff protocol payload (skip protocol header if applicable)
            const uint8_t* sniff_ptr = frame.payload;
            uint16_t sniff_len = frame.payload_size;
            // Our test protocol (0x88B5) carries an 8-byte header before the Message
            if (prot == Ethernet::PROTOCOL_TEST && sniff_len >= 8) {
                sniff_ptr += 8;
                sniff_len -= 8;
            }
            Sniffer::log_message("NIC TX (Broadcast via Shared+Raw)", sniff_ptr, sniff_len);
            // Return success if either engine succeeded
            result = (shared_result > 0 || raw_result > 0) ? static_cast<int>(size) : -1;
        } else if (is_same_vm(dst)) {
            // Unicast intra-VM: same VM ID (first 5 bytes match)
            result = _shared.send(frame);
            // Sniff protocol payload (skip protocol header if applicable)
            const uint8_t* sniff_ptr = frame.payload;
            uint16_t sniff_len = frame.payload_size;
            if (prot == Ethernet::PROTOCOL_TEST && sniff_len >= 8) {
                sniff_ptr += 8;
                sniff_len -= 8;
            }
            Sniffer::log_message("NIC TX (Shared)", sniff_ptr, sniff_len);
        } else {
            // Unicast inter-VM: different VM
            result = _raw.send(frame);
            // Sniff protocol payload (skip protocol header if applicable)
            const uint8_t* sniff_ptr = frame.payload;
            uint16_t sniff_len = frame.payload_size;
            if (prot == Ethernet::PROTOCOL_TEST && sniff_len >= 8) {
                sniff_ptr += 8;
                sniff_len -= 8;
            }
            Sniffer::log_message("NIC TX (Raw)", sniff_ptr, sniff_len);
        }

        return result;
    }

    int receive_impl(BufferType* buf, Address* src, Address* dst, void* data, unsigned int size)
    {
        Frame& f = buf->data;

        if (src) *src = Ethernet::from_bytes(f.src);
        if (dst) *dst = Ethernet::from_bytes(f.dst);

        unsigned int copy_len = (size < f.payload_size)
                                ? size
                                : f.payload_size;

        std::memcpy(data, f.payload, copy_len);

        // std::cout << "[NIC] receive(Buffer*): decapsulated payload_size="
        //           << copy_len << "\n";

        return static_cast<int>(copy_len);
    }

    void free_impl(BufferType* buf)
    {
        if (!buf) return;

        std::lock_guard<std::mutex> lock(_ring_mutex);

        // Calcula índice do buffer no ring
        ptrdiff_t index = buf - _buffer_ring;

        if (index < 0 || index >= BUFFER_SIZE) {
            // Invalid buffer - probably from RX callback, ignore silently
            return;
        }

        // Avança tail (libera buffer)
        _tail.store((_tail.load() + 1) % BUFFER_SIZE);
    }

    const Address& address_impl() const { return _mac; }

    // ===================================================
    // P6: QUADRANT AND RSU MANAGEMENT
    // ===================================================

    /**
     * Get current quadrant
     * @return Current quadrant (1-4), or QUADRANT_NONE (0) if not in a quadrant
     */
    Quadrant get_quadrant() const {
        return _current_quadrant;
    }

    /**
     * Set current quadrant (used when vehicle migrates)
     * @param quadrant New quadrant (1-4)
     */
    void set_quadrant(Quadrant quadrant) {
        Debug::log("[NIC] Quadrant changed: ", quadrant_str(_current_quadrant),
                   " -> ", quadrant_str(quadrant));
        _current_quadrant = quadrant;
    }

    /**
     * Check if this is an RSU (Road Side Unit)
     * @return true if RSU (fixed leader), false if vehicle
     */
    bool is_rsu() const {
        return _is_rsu;
    }

private:
    bool is_global_broadcast(const Address& a) const
    {
        // Broadcast global: FF:FF:FF:FF:FF:FF
        for (auto b : a.bytes) {
            if (b != 0xFF) {
                return false;
            }
        }
        return true;
    }

    bool is_vm_broadcast(const Address& a) const
    {
        // Broadcast local VM: primeiros 5 bytes da VM + FF
        return (is_same_vm(a) && a.bytes[5] == 0xFF);
    }

    bool is_broadcast(const Address& a) const
    {
        return is_global_broadcast(a) || is_vm_broadcast(a);
    }

    std::string mac_to_str(const Address& a) const
    {
        char buf[32];
        std::snprintf(buf, sizeof(buf),
                      "%02X:%02X:%02X:%02X:%02X:%02X",
                      a.bytes[0], a.bytes[1], a.bytes[2],
                      a.bytes[3], a.bytes[4], a.bytes[5]);
        return std::string(buf);
    }

    bool is_same_vm(const Address& dst) const
    {
        // Compara primeiros 5 bytes do MAC (VM ID)
        // Último byte = Especialização/Process ID (pode ser diferente na mesma VM)
        return std::memcmp(_mac.bytes.data(), dst.bytes.data(), 5) == 0;
    }

    // callbacks de RX vindos das engines
    void on_frame_from_shared(const Frame& frame)
    {
        // std::cout << "[NIC] on_frame_from_shared: NIC=" << this << " MAC=" << mac_to_str(_mac) << std::endl;
        dispatch_frame(frame, /*from_shared=*/true);
    }

    void on_frame_from_raw(const Frame& frame)
    {
        dispatch_frame(frame, /*from_shared=*/false);
    }

    void dispatch_frame(const Frame& frame, bool from_shared)
    {
        Debug::log("[NIC] RX frame proto=0x", std::hex, frame.ethertype, std::dec);
        // Filtragem de destino:
        // - Sempre aceita se for para meu MAC exato
        // - Aceita broadcasts (global ou da VM)
        // - Se veio do SharedEngine, aceita também unicast intra-VM (mesmo VM ID, especialização diferente)
        bool accepted = false;
        if (std::memcmp(frame.dst, _mac.bytes.data(), 6) == 0) {
            accepted = true;
        } else if (is_broadcast(Ethernet::from_bytes(frame.dst))) {
            accepted = true;
        } else if (from_shared && is_same_vm(Ethernet::from_bytes(frame.dst))) {
            accepted = true;
        }

        if (!accepted) {
            return;  // Não é para esta NIC
        }

        Debug::log("[NIC] Frame accepted -> passing to Protocol");

        // Usa ring buffer para frames recebidos também
        BufferType* buf = alloc_internal();
        if (!buf) {
            return;  // No buffer available
        }

        buf->data = frame;

        // notifica todos os observers interessados nesse protocolo
        Debug::log("[NIC] Notifying protocol 0x", std::hex, frame.ethertype, std::dec);
        if (!ObservedBase::notify(frame.ethertype, buf)) {
            Debug::log("[NIC] No observer for protocol 0x", std::hex, frame.ethertype, std::dec);
            // ninguém ouviu -> libera buffer de volta pro ring
            free(buf);
        } // else {
            // std::cout << "[NIC] Protocol notified successfully" << std::endl;
        // }
    }

    // -------------------------------------
    // PRIVATE: Internal buffer allocation for RX
    // -------------------------------------
    BufferType* alloc_internal()
    {
        std::lock_guard<std::mutex> lock(_ring_mutex);

        uint32_t current_head = _head.load();
        uint32_t next_head = (current_head + 1) % BUFFER_SIZE;

        // Verifica se ring está cheio
        if (next_head == _tail.load()) {
            return nullptr;  // Ring full
        }

        BufferType* buf = &_buffer_ring[current_head];

        // Avança head
        _head.store(next_head);


        return buf;
    }

private:
    Address      _mac;
    RawEngine&   _raw;
    SharedEngine&_shared;

    // Ring Buffer management
    BufferType _buffer_ring[BUFFER_SIZE];
    std::atomic<uint32_t> _head;
    std::atomic<uint32_t> _tail;
    std::mutex _ring_mutex;

    // P6: Quadrant and RSU state
    bool _is_rsu;                    // true if this is an RSU (Road Side Unit - fixed leader)
    Quadrant _current_quadrant;      // Current quadrant (1-4), or QUADRANT_NONE (0)
};
