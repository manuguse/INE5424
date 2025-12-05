#ifndef COMMUNICATOR_H
#define COMMUNICATOR_H

#include <cstdint>
#include <cstring>
#include <atomic>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <thread>
#include "debug.h"

/**
 * Communicator - API única entre Component e IPC
 *
 * Responsabilidades:
 * - Recebe mensagens do IPC via thread interna
 * - Guarda em fila interna (Component pode demorar para processar)
 * - Fornece send() para Component enviar mensagens
 * - Fornece receive() para Component pegar mensagens da fila
 *
 * Template IPC pode ser:
 * - MockIPC (para testes)
 * - ComponentIPCChannel (para produção)
 *
 * Address = {MAC, Port}
 * - MAC: identifica VM/veículo
 * - Port: identifica Component (é o origin)
 */
template <typename IPC>
class Communicator {
public:
    // =========================================================
    // Tipos de Mensagem
    // =========================================================
    enum MsgType : uint8_t {
        MSG_UNKNOWN      = 0x00,
        MSG_INTEREST     = 0x01,
        MSG_RESPONSE     = 0x02,
        MSG_JOIN         = 0x03,
        MSG_KEY_DIST     = 0x04,
        MSG_PTP          = 0x05,
        MSG_SHUTDOWN     = 0xFF
    };

    // =========================================================
    // Tipos da IPC
    // =========================================================
    using Address = typename IPC::Address;
    static constexpr unsigned int MTU = IPC::MTU;

    // =========================================================
    // Estrutura de mensagem na fila interna
    // =========================================================
    struct QueuedMessage {
        MsgType type;
        Address from;           // De quem veio
        uint64_t timestamp;
        uint16_t payload_size;
        uint8_t payload[MTU];

        QueuedMessage() : type(MSG_UNKNOWN), timestamp(0), payload_size(0) {
            std::memset(payload, 0, MTU);
        }
    };

    // =========================================================
    // Header das mensagens no wire
    // =========================================================
    struct Header {
        uint8_t  msg_type;
        uint64_t timestamp;
    } __attribute__((packed));

    static constexpr unsigned int HEADER_SIZE = sizeof(Header);
    static constexpr unsigned int MAX_PAYLOAD = MTU - HEADER_SIZE;

    // =========================================================
    // Construtor / Destrutor
    // =========================================================

    /**
     * Construtor
     * @param ipc: Ponteiro para IPC
     * @param address: Endereço deste Communicator {MAC, Port}
     */
    Communicator(IPC* ipc, const Address& address)
        : _ipc(ipc)
        , _address(address)
        , _running(true)
    {
        Debug::log("[Communicator] Created mac=", format_mac(_address.mac),
                   " port=", _address.port);

        // Inicia thread que recebe do IPC
        _receiver_thread = std::thread(&Communicator::receiver_loop, this);
    }

    ~Communicator() {
        Debug::log("[Communicator] Destroying...");
        _running = false;

        // Acorda thread se estiver bloqueada
        _queue_cv.notify_all();

        // Espera thread terminar
        if (_receiver_thread.joinable()) {
            _receiver_thread.join();
        }

        Debug::log("[Communicator] Destroyed");
    }

    // =========================================================
    // SEND - Envia mensagem via IPC
    // =========================================================

    /**
     * Envia mensagem
     * @param type: Tipo da mensagem
     * @param to: Endereço destino {MAC, Port}
     * @param payload: Dados (pode ser nullptr se size=0)
     * @param payload_size: Tamanho do payload
     * @return: true se enviou
     */
    bool send(MsgType type, const Address& to,
              const void* payload, uint16_t payload_size) {

        if (payload_size > MAX_PAYLOAD) {
            Debug::log("[Communicator] ERROR: payload too large");
            return false;
        }

        // Monta mensagem: Header + Payload
        uint8_t buffer[MTU];
        uint16_t offset = 0;

        // Header
        Header hdr;
        hdr.msg_type = static_cast<uint8_t>(type);
        hdr.timestamp = _ipc->get_sync_timestamp_us();

        std::memcpy(buffer + offset, &hdr, HEADER_SIZE);
        offset += HEADER_SIZE;

        // Payload
        if (payload_size > 0 && payload != nullptr) {
            std::memcpy(buffer + offset, payload, payload_size);
            offset += payload_size;
        }

        // Envia via IPC
        int result = _ipc->send_impl(_address, to, buffer, offset);

        Debug::log("[Communicator] SEND type=", static_cast<int>(type),
                   " to=", format_mac(to.mac), ":", to.port,
                   " size=", offset);

        return (result > 0);
    }

    // =========================================================
    // RECEIVE - Pega mensagem da fila interna (bloqueia se vazia)
    // =========================================================

    /**
     * Recebe mensagem da fila (bloqueia até ter mensagem)
     * @param msg: Estrutura para receber a mensagem
     * @return: true se recebeu, false se shutdown
     */
    bool receive(QueuedMessage* msg) {
        std::unique_lock<std::mutex> lock(_queue_mutex);

        // Espera ter mensagem ou shutdown
        _queue_cv.wait(lock, [this] {
            return !_queue.empty() || !_running;
        });

        // Shutdown sem mensagens
        if (!_running && _queue.empty()) {
            return false;
        }

        // Pega da fila
        *msg = _queue.front();
        _queue.pop();

        Debug::log("[Communicator] RECV type=", static_cast<int>(msg->type),
                   " from=", format_mac(msg->from.mac), ":", msg->from.port,
                   " payload=", msg->payload_size);

        return true;
    }

    /**
     * Tenta receber sem bloquear
     * @return: true se tinha mensagem
     */
    bool try_receive(QueuedMessage* msg) {
        std::lock_guard<std::mutex> lock(_queue_mutex);

        if (_queue.empty()) {
            return false;
        }

        *msg = _queue.front();
        _queue.pop();
        return true;
    }

    /**
     * Verifica se há mensagens na fila
     */
    bool has_messages() const {
        std::lock_guard<std::mutex> lock(_queue_mutex);
        return !_queue.empty();
    }

    // =========================================================
    // Controle
    // =========================================================

    void shutdown() {
        _running = false;
        _queue_cv.notify_all();
    }

    bool is_running() const { return _running; }

    const Address& address() const { return _address; }
    uint16_t port() const { return _address.port; }

    uint64_t get_sync_timestamp_us() const {
        return _ipc->get_sync_timestamp_us();
    }

private:
    // =========================================================
    // Thread que recebe do IPC e coloca na fila
    // =========================================================
    void receiver_loop() {
        Debug::log("[Communicator] Receiver thread started");

        while (_running) {
            uint8_t buffer[MTU];
            Address from;

            // Bloqueia no IPC
            int size = _ipc->receive_impl(&from, buffer, MTU, _address.port);

            if (size <= 0) {
                if (!_running) break;
                continue;
            }

            // Verifica tamanho mínimo
            if (static_cast<unsigned int>(size) < HEADER_SIZE) {
                Debug::log("[Communicator] Message too small, ignoring");
                continue;
            }

            // Extrai header
            Header hdr;
            std::memcpy(&hdr, buffer, HEADER_SIZE);

            // Monta QueuedMessage
            QueuedMessage msg;
            msg.type = static_cast<MsgType>(hdr.msg_type);
            msg.from = from;
            msg.timestamp = hdr.timestamp;
            msg.payload_size = static_cast<uint16_t>(size - HEADER_SIZE);

            if (msg.payload_size > 0) {
                std::memcpy(msg.payload, buffer + HEADER_SIZE, msg.payload_size);
            }

            // Coloca na fila
            {
                std::lock_guard<std::mutex> lock(_queue_mutex);
                _queue.push(msg);
            }
            _queue_cv.notify_one();

            // Se shutdown, para
            if (msg.type == MSG_SHUTDOWN) {
                _running = false;
                break;
            }
        }

        Debug::log("[Communicator] Receiver thread stopped");
    }

    // =========================================================
    // Helper
    // =========================================================
    static std::string format_mac(const uint8_t* mac) {
        char buf[18];
        snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        return std::string(buf);
    }

    // =========================================================
    // Membros
    // =========================================================
    IPC* _ipc;
    Address _address;
    std::atomic<bool> _running;

    // Fila de mensagens recebidas
    std::queue<QueuedMessage> _queue;
    mutable std::mutex _queue_mutex;
    std::condition_variable _queue_cv;

    // Thread que recebe do IPC
    std::thread _receiver_thread;
};

#endif // COMMUNICATOR_H