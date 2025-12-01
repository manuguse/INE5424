#ifndef IPC_CHANNEL_H
#define IPC_CHANNEL_H

#include <cstdint>
#include <cstring>
#include <chrono>
#include <array>
#include <thread>
#include <atomic>
#include <initializer_list>
#include "debug.h"
#include "component_ipc_channel.h"
#include "observer.h"
#include "message.h"  // para construir MSG_SHUTDOWN e acordar observers

/**
 * IPCChannel - Channel implementation for Component processes with Observer pattern
 *
 * Provides same interface as Protocol but uses ComponentIPCChannel internally
 * instead of NIC/engines. This allows Components to run as separate processes
 * and communicate with Gateway via IPC.
 *
 * Uses Observer pattern to route messages to correct Communicators by port:
 * - Communicator registers as observer with its port
 * - Gateway notifies IPCChannel when message arrives
 * - IPCChannel notifies only the Communicator listening on that port
 *
 * Used in Gateway architecture:
 * - Gateway Process: Uses Protocol with NIC + engines, notifies IPCChannel
 * - Component Process: Uses IPCChannel with ComponentIPCChannel, receives via Observer
 */

// Message data passed via Observer pattern
struct IPCMessage {
    unsigned int src_port;
    unsigned int size;
    uint8_t data[1500];  // MTU
};

class IPCChannel : public Concurrent_Observed<IPCMessage, unsigned int> {
public:
    // ===================================================
    // ADDRESS SYSTEM (compatible with Protocol)
    // ===================================================
    struct EthernetAddress {
        std::array<uint8_t, 6> bytes;

        EthernetAddress() : bytes{{0, 0, 0, 0, 0, 0}} {}

        EthernetAddress(std::array<uint8_t, 6> b) : bytes(b) {}

        EthernetAddress(std::initializer_list<uint8_t> init) {
            auto it = init.begin();
            for (size_t i = 0; i < 6 && it != init.end(); ++i, ++it) {
                bytes[i] = *it;
            }
        }

        bool operator==(const EthernetAddress& other) const {
            return bytes == other.bytes;
        }
    };

    using NIC_Address = EthernetAddress;

    struct Address {
        NIC_Address paddr;      // Dummy MAC (not used in IPC)
        unsigned int port;      // Virtual port

        Address() : port(0) {}
        Address(const NIC_Address& pa) : paddr(pa), port(static_cast<unsigned int>(pa.bytes[5])) {}
        Address(const NIC_Address& pa, unsigned int p) : paddr(pa), port(p) {}

        bool operator==(const Address& other) const {
            return port == other.port;  // IPC only cares about ports
        }

        bool operator!=(const Address& other) const {
            return !(*this == other);
        }
    };

    // ===================================================
    // CONSTANTS (compatible with Protocol)
    // ===================================================
    static constexpr unsigned int MTU = ComponentIPCChannel::MTU;

    // ===================================================
    // SINGLETON API (compatible with Protocol)
    // ===================================================
    static IPCChannel& instance() {
        static IPCChannel _instance;
        return _instance;
    }

    // ===================================================
    // SEND IMPLEMENTATION
    // ===================================================
    int send_impl(const Address& from, const Address& to, const void* data, unsigned int size) {
        if (size > MTU) {
            Debug::log("[IPCChannel] ERROR: Message size ", size, " exceeds MTU ", MTU);
            return -1;
        }

        Debug::log("[IPCChannel] SEND src_port=", from.port, " dst_port=", to.port, " size=", size);

        // Send via ComponentIPCChannel to Gateway
        int result = ComponentIPCChannel::write(
            static_cast<uint16_t>(from.port),   // src_port
            static_cast<uint16_t>(to.port),     // dst_port
            static_cast<const uint8_t*>(data),  // data
            static_cast<uint16_t>(size)         // size
        );

        Debug::log("[IPCChannel] SEND result bytes=", result);
        return result;
    }

    // ===================================================
    // IPC READER THREAD (runs in Component processes)
    // ===================================================
    // Reads from ComponentIPCChannel and notifies observers
    void start_ipc_reader() {
        if (_ipc_reader_running.load()) {
            Debug::log("[IPCChannel] IPC reader already running");
            return;
        }

        _ipc_reader_running.store(true);
        _ipc_reader_thread = std::thread([this]() {
            Debug::log("[IPCChannel] IPC reader thread started");

            while (_ipc_reader_running.load()) {
                uint16_t src_port, dst_port;
                uint8_t buffer[ComponentIPCChannel::MTU];

                // Read from IPC (blocks until message arrives)
                int size = ComponentIPCChannel::read(&src_port, &dst_port, buffer, ComponentIPCChannel::MTU);

                if (size > 0 && _ipc_reader_running.load()) {
                    Debug::log("[IPCChannel] IPC reader got ", size, " bytes from port ", src_port, " to port ", dst_port);

                    // Create IPCMessage on heap
                    IPCMessage* msg = new IPCMessage();
                    msg->src_port = src_port;
                    msg->size = static_cast<unsigned int>(size);
                    std::memcpy(msg->data, buffer, size);

                    // Broadcast (port 255): notify ALL observers
                    // Unicast: notify only observers for specific port
                    bool notified = false;
                    if (dst_port == 0xFF || dst_port == 255) {
                        // Broadcast to ALL components
                        notified = this->notify_all(dst_port, msg);
                        Debug::log("[IPCChannel] IPC reader broadcast to ALL observers: ", (notified ? "YES" : "NO"));
                    } else {
                        // Unicast to specific port
                        notified = this->notify(dst_port, msg);
                        Debug::log("[IPCChannel] IPC reader notified ", (notified ? "YES" : "NO"), " observers for port ", dst_port);
                    }

                    // If no one was notified, delete the message to prevent leak
                    if (!notified) {
                        delete msg;
                    }
                }
            }

            Debug::log("[IPCChannel] IPC reader thread stopped");
        });
    }

    void stop_ipc_reader() {
        if (!_ipc_reader_running.load()) {
            return;
        }

        Debug::log("[IPCChannel] Stopping IPC reader thread...");
        _ipc_reader_running.store(false);

        // Acordar observers (Communicators) que podem estar bloqueados em updated()
        // Envia um poison pill (MSG_SHUTDOWN) via Observer para todos os ports
        // Isso permite que as threads dos Communicators saiam imediatamente.
        shutdown_observers(255);

        if (_ipc_reader_thread.joinable()) {
            _ipc_reader_thread.join();
        }

        Debug::log("[IPCChannel] IPC reader thread stopped");
    }

    // ===================================================
    // INTERRUPT / POISON OBSERVERS (acordar bloqueios em updated())
    // ===================================================
    // Envia uma mensagem MSG_SHUTDOWN pelos observers para o(s) port(s) informados.
    // Retorna true se algum observer foi notificado.
    bool shutdown_observers(unsigned int dst_port) {
        // Construir uma Message simples de shutdown
        Message m;
        m.msg_type = MSG_SHUTDOWN;
        m.origin = 0;
        m.size = 0; // sem payload

        // Alocar IPCMessage e serializar a Message nele
        IPCMessage* ev = new IPCMessage();
        ev->src_port = 0;
        ev->size = m.serialize(ev->data);

        bool notified = false;
        if (dst_port == 0xFF || dst_port == 255) {
            notified = this->notify_all(dst_port, ev);
            Debug::log("[IPCChannel] Shutdown broadcast to ALL observers: ", (notified ? "YES" : "NO"));
        } else {
            notified = this->notify(dst_port, ev);
            Debug::log("[IPCChannel] Shutdown notify to observers for port ", dst_port, ": ", (notified ? "YES" : "NO"));
        }

        if (!notified) {
            // Evitar vazamento se ninguém estiver ouvindo
            delete ev;
        }

        return notified;
    }

    // Conveniência estática (similar a NIC::interrupt): permite acordar observers
    // a partir de qualquer lugar sem precisar do singleton explicitamente.
    static void interrupt(unsigned int dst_port) {
        instance().shutdown_observers(dst_port);
    }

    // ===================================================
    // RECEIVE IMPLEMENTATION (compatible with Protocol - used by Communicator)
    // ===================================================
    // NOTE: Communicator should use Observer pattern via attach() + updated()
    // This method kept for compatibility but uses Observer internally
    int receive_impl(Address* from, void* data, unsigned int size, unsigned int local_port) {
        Debug::log("[IPCChannel] ERROR: receive_impl() deprecated - use Observer pattern (attach + updated)");
        return -1;
    }

    // ===================================================
    // PTP TIMESTAMP (compatible with Protocol)
    // ===================================================
    uint64_t get_sync_timestamp_us() const {
        auto now = std::chrono::system_clock::now();
        auto duration = now.time_since_epoch();
        return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
    }

private:
    IPCChannel() : _ipc_reader_running(false) {
        Debug::log("[IPCChannel] Constructed (IPC-only channel with Observer pattern)");
    }

    ~IPCChannel() {
        stop_ipc_reader();
        Debug::log("[IPCChannel] Destroyed");
    }

    // Delete copy/move constructors (singleton)
    IPCChannel(const IPCChannel&) = delete;
    IPCChannel& operator=(const IPCChannel&) = delete;
    IPCChannel(IPCChannel&&) = delete;
    IPCChannel& operator=(IPCChannel&&) = delete;

    // IPC reader thread members
    std::thread _ipc_reader_thread;
    std::atomic<bool> _ipc_reader_running;
};

#endif // IPC_CHANNEL_H
