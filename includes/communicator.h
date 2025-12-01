#pragma once

#include <cstring>
#include "debug.h"
#include "message.h"
#include "sniffer.h"
#include "component_ipc_channel.h"

// Communication End-Point (for client classes)
// Fornece API de alto nível para aplicações usando Messages
template <typename Channel>  // Channel = Protocol<NIC>
class Communicator
{
public:
    using Address = typename Channel::Address;
    using NIC_Address = typename Channel::NIC_Address;

private:
    Channel* _channel;   // Ponteiro para Protocol instance específico
    Address _address;    // Meu endereço completo (MAC + porta)

public:
    // Construtor: registra este Communicator no endereço especificado
    Communicator(Channel* channel, const Address& address)
        : _channel(channel), _address(address)
    {
        Debug::log("[Communicator] Created at port ", _address.port);
        // Protocol instance is already attached by constructor, ready to use
    }

    // Destructor: desregistra do Protocol
    ~Communicator()
    {
        Debug::log("[Communicator] Destroyed from port ", _address.port);
        // Protocol singleton permanece, não fazemos detach global
    }

    // ===================================================
    // SEND: Envia uma Message (sempre broadcast conforme PDF)
    // ===================================================
    bool send(const Message* message)
    {
        // Serializa a Message para buffer
        uint8_t buffer[Message::MAX_PAYLOAD + 8];
        uint16_t size = message->serialize(buffer);

        // Cria endereço de broadcast (FF:FF:FF:FF:FF:FF) - porta = 0xFF = 255
        NIC_Address broadcast_mac{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
        Address broadcast(broadcast_mac);  // porta = último byte = 0xFF = 255

        Debug::log("[Communicator] SEND ", size, " bytes from port ", _address.port, " to broadcast");
        Sniffer::log_message("Communicator SEND", buffer, size);

        // Envia via Protocol instance passando nosso endereço como origem
        int result = _channel->send_impl(_address, broadcast, buffer, size);

        return (result > 0);
    }

    // ===================================================
    // SEND com destino específico (para testes)
    // ===================================================
    bool send_to(const Address& dest, const Message* message)
    {
        uint8_t buffer[Message::MAX_PAYLOAD + 8];
        uint16_t size = message->serialize(buffer);

        Debug::log("[Communicator] SEND_TO ", size, " bytes from port ", _address.port, " to port ", dest.port);
        Sniffer::log_message("Communicator SEND_TO", buffer, size);

        int result = _channel->send_impl(_address, dest, buffer, size);
        return (result > 0);
    }

    // ===================================================
    // PTP: Get synchronized timestamp
    // ===================================================
    uint64_t get_sync_timestamp_us() const
    {
        return _channel->get_sync_timestamp_us();
    }

    // ===================================================
    // P6: GROUP MANAGEMENT AND SECURITY
    // ===================================================

    /**
     * Get reference to GroupManager (for accessing session_key)
     */
    auto& get_group_manager()
    {
        return _channel->get_group_manager();
    }

    /**
     * Handle JOIN message (forward to Protocol)
     */
    template<typename JoinMessage, typename Addr>
    void handle_join(const JoinMessage& join_msg, const Addr& sender)
    {
        _channel->handle_join(join_msg, sender);
    }

    /**
     * Handle KEY_DISTRIBUTION message (forward to Protocol)
     */
    template<typename KeyDistMessage>
    void handle_key_distribution(const KeyDistMessage& key_msg)
    {
        _channel->handle_key_distribution(key_msg);
    }

    // ===================================================
    // RECEIVE: Recebe uma Message (bloqueia até chegar)
    // ===================================================
    bool receive(Message* message)
    {
        // Buffer temporário para receber dados do Protocol
        uint8_t buffer[Message::MAX_PAYLOAD + 8];
        Address from;

        Debug::log("[Communicator] RECEIVE waiting on port ", _address.port, "...");

        // Chama Protocol instance receive() que já filtra por porta
        // Este método bloqueia até chegar mensagem na porta especificada
        int size = _channel->receive_impl(&from, buffer, sizeof(buffer), _address.port);

        if (size > 0) {
            // Deserializa buffer para Message
            message->deserialize(buffer);

            Debug::log("[Communicator] RECEIVE got ", size,
                      " bytes from port ", from.port,
                      " (origin=", message->origin, ")");
            Sniffer::log_message("Communicator RECV", buffer, static_cast<uint16_t>(size));

            return true;
        }

        return false;
    }

    // ===================================================
    // RECEIVE com timeout (não-bloqueante)
    // ===================================================
    bool try_receive(Message* message, int timeout_ms = 0)
    {
        // Por enquanto, apenas chama receive() normal
        // TODO: Implementar timeout real usando condition_variable com timeout
        return receive(message);
    }

    // ===================================================
    // Wrappers compatíveis com Channel::send_impl/receive_impl
    // Permitem usar Communicator como Channel em componentes existentes
    // ===================================================
    int send_impl(const Address& from, const Address& to, const void* data, unsigned int size)
    {
        return _channel->send_impl(from, to, data, size);
    }

    int receive_impl(Address* from, void* data, unsigned int size, unsigned int local_port)
    {
        return _channel->receive_impl(from, data, size, local_port);
    }

    // ===================================================
    // Getters
    // ===================================================
    const Address& address() const { return _address; }
    unsigned int port() const { return _address.port; }

    // ===================================================
    // IPC METHODS (Inter-Process Communication)
    // For components running as separate processes (P3+)
    // ===================================================

    /**
     * Initialize IPC (Gateway process only)
     * Creates shared ring buffer
     */
    static void init_ipc()
    {
        ComponentIPCChannel::initialize();
    }

    /**
     * Attach to IPC (Component processes)
     * Connects to existing shared ring buffer
     */
    static void attach_ipc()
    {
        ComponentIPCChannel::attach();
    }

    /**
     * Send message via IPC to Gateway
     * Used by components running as separate processes
     *
     * @param message Message to send
     * @param dst_port Destination port (0xFF for broadcast to network)
     * @return true if sent successfully
     */
    bool send_ipc(const Message* message, uint16_t dst_port = 0xFF)
    {
        // Serializa a Message para buffer
        uint8_t buffer[Message::MAX_PAYLOAD + 8];
        uint16_t size = message->serialize(buffer);

        Debug::log("[Communicator::send_ipc] Sending ", size, " bytes from port ", _address.port, " to port ", dst_port);

        // Escreve no ring IPC
        int result = ComponentIPCChannel::write(
            static_cast<uint16_t>(_address.port),  // src_port
            dst_port,                               // dst_port
            buffer,                                 // data
            size                                    // size
        );

        return (result > 0);
    }

    /**
     * Receive message via IPC from Gateway
     * Used by components running as separate processes
     * BLOCKS until message for this port arrives
     *
     * @param message Output message
     * @return true if received successfully
     *
     * NOTE: This implementation reads from shared ring and filters by dst_port.
     * Messages not for this port are discarded (limitation of single ring architecture).
     * For production, consider per-component queues or better filtering mechanism.
     */
    bool receive_ipc(Message* message)
    {
        uint16_t src_port, dst_port;
        uint8_t buffer[ComponentIPCChannel::MTU];

        Debug::log("[Communicator::receive_ipc] Waiting on port ", _address.port, "...");

        // Read from ring - may need to filter
        // TODO: This is inefficient if multiple Communicators are reading
        // Better solution: Protocol writes to ring, Communicators have their own queues
        while (true) {
            int size = ComponentIPCChannel::read(&src_port, &dst_port, buffer, ComponentIPCChannel::MTU);

            if (size > 0) {
                // Check if message is for us
                if (dst_port == _address.port || dst_port == 0xFF) {
                    // Message for us!
                    message->deserialize(buffer);

                    Debug::log("[Communicator::receive_ipc] Received ", size,
                              " bytes from port ", src_port,
                              " (origin=", message->origin, ")");

                    return true;
                } else {
                    // Not for us - message is lost (limitation of architecture)
                    // In proper implementation, we'd have per-component queues
                    Debug::log("[Communicator::receive_ipc] WARNING: Discarding message for port ", dst_port,
                              " (we are port ", _address.port, ")");
                    // Continue reading
                }
            }
        }

        return false;
    }

private:
    // Communicator não precisa ser Observer porque o Protocol
    // já faz a filtragem por porta e entrega diretamente via receive()
};

// =======================================================
// TEMPLATE SPECIALIZATION FOR IPCChannel
// Uses Observer pattern for message routing
// =======================================================
#include "ipc_channel.h"
#include "observer.h"

template <>
class Communicator<IPCChannel> : public Concurrent_Observer<IPCMessage, unsigned int>
{
public:
    using Channel = IPCChannel;
    using Address = typename Channel::Address;
    using NIC_Address = typename Channel::NIC_Address;

private:
    Channel* _channel;
    Address _address;

public:
    // Construtor: registra este Communicator como Observer no IPCChannel
    Communicator(Channel* channel, const Address& address)
        : _channel(channel), _address(address)
    {
        Debug::log("[Communicator<IPCChannel>] Created at port ", _address.port);

        // Start IPC reader thread if not already running
        _channel->start_ipc_reader();

        // Register as observer for our port
        _channel->attach(this, _address.port);
        Debug::log("[Communicator<IPCChannel>] Attached as observer for port ", _address.port);
    }

    // Destructor: desregistra do IPCChannel
    ~Communicator()
    {
        Debug::log("[Communicator<IPCChannel>] Detaching from port ", _address.port);
        _channel->detach(this, _address.port);
        Debug::log("[Communicator<IPCChannel>] Destroyed from port ", _address.port);
    }

    // ===================================================
    // SEND: Envia uma Message (sempre broadcast conforme PDF)
    // ===================================================
    bool send(const Message* message)
    {
        // Serializa a Message para buffer
        uint8_t buffer[Message::MAX_PAYLOAD + 8];
        uint16_t size = message->serialize(buffer);

        // Cria endereço de broadcast (FF:FF:FF:FF:FF:FF) - porta = 0xFF = 255
        NIC_Address broadcast_mac{{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
        Address broadcast(broadcast_mac);  // porta = último byte = 0xFF = 255

        Debug::log("[Communicator<IPCChannel>] SEND ", size, " bytes from port ", _address.port, " to broadcast");
        Sniffer::log_message("Communicator<IPCChannel> SEND", buffer, size);

        // Envia via IPCChannel
        int result = _channel->send_impl(_address, broadcast, buffer, size);

        return (result > 0);
    }

    // ===================================================
    // SEND com destino específico
    // ===================================================
    bool send_to(const Address& dest, const Message* message)
    {
        uint8_t buffer[Message::MAX_PAYLOAD + 8];
        uint16_t size = message->serialize(buffer);

        Debug::log("[Communicator<IPCChannel>] SEND_TO ", size, " bytes from port ", _address.port, " to port ", dest.port);
        Sniffer::log_message("Communicator<IPCChannel> SEND_TO", buffer, size);

        int result = _channel->send_impl(_address, dest, buffer, size);
        return (result > 0);
    }

    // ===================================================
    // PTP: Get synchronized timestamp
    // ===================================================
    uint64_t get_sync_timestamp_us() const
    {
        return _channel->get_sync_timestamp_us();
    }

    // ===================================================
    // RECEIVE: Usa Observer pattern (updated())
    // ===================================================
    bool receive(Message* message)
    {
        Debug::log("[Communicator<IPCChannel>] RECEIVE waiting on port ", _address.port, " via Observer...");

        // Block until message arrives via Observer pattern
        IPCMessage* ipc_msg = this->updated();

        if (ipc_msg) {
            // Deserialize buffer to Message
            message->deserialize(ipc_msg->data);

            Debug::log("[Communicator<IPCChannel>] RECEIVE got ", ipc_msg->size,
                      " bytes from port ", ipc_msg->src_port,
                      " (origin=", message->origin, ")");
            Sniffer::log_message("Communicator<IPCChannel> RECV", ipc_msg->data, static_cast<uint16_t>(ipc_msg->size));

            // Delete the message (allocated by Gateway on heap)
            delete ipc_msg;

            return true;
        }

        return false;
    }

    // ===================================================
    // RECEIVE com timeout (não-bloqueante)
    // ===================================================
    bool try_receive(Message* message, int timeout_ms = 0)
    {
        // Por enquanto, apenas chama receive() normal
        // TODO: Implementar timeout real
        return receive(message);
    }

    // ===================================================
    // Wrappers compatíveis com Channel::send_impl/receive_impl
    // ===================================================
    int send_impl(const Address& from, const Address& to, const void* data, unsigned int size)
    {
        return _channel->send_impl(from, to, data, size);
    }

    int receive_impl(Address* from, void* data, unsigned int size, unsigned int local_port)
    {
        // Use Observer pattern internally via receive()
        // This maintains compatibility with old API while using new architecture

        // Block until message arrives via Observer pattern
        IPCMessage* ipc_msg = this->updated();

        if (ipc_msg) {
            // Copy data to output buffer
            unsigned int copy_size = (ipc_msg->size < size) ? ipc_msg->size : size;
            std::memcpy(data, ipc_msg->data, copy_size);

            // Set source address
            if (from) {
                from->port = ipc_msg->src_port;
            }

            Debug::log("[Communicator<IPCChannel>] receive_impl got ", ipc_msg->size, " bytes from port ", ipc_msg->src_port);

            // Delete the message (allocated by IPC reader thread)
            delete ipc_msg;

            return static_cast<int>(copy_size);
        }

        return -1;
    }

    // ===================================================
    // Getters
    // ===================================================
    const Address& address() const { return _address; }
    unsigned int port() const { return _address.port; }

    // ===================================================
    // IPC METHODS (for compatibility)
    // ===================================================
    static void init_ipc()
    {
        ComponentIPCChannel::initialize();
    }

    static void attach_ipc()
    {
        ComponentIPCChannel::attach();
    }
};