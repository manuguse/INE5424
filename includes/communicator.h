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
 *  Template IPC existiu por conta de testes em um MockIPC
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
        MSG_RESPONSE     = 0x00,
        MSG_INTEREST     = 0x01,
        MSG_PTP          = 0x02,
        MSG_KEYDIST      = 0x03,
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
        uint16_t data_type;     // TEDS type code
        uint32_t period;        // Período em us
        uint32_t session_key;   // Chave de sessão
        uint16_t payload_size;
        uint8_t payload[MTU];

        QueuedMessage()
            : type(MSG_RESPONSE)
            , timestamp(0)
            , data_type(0)
            , period(0)
            , session_key(0)
            , payload_size(0)
        {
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
     * @param port: Port (origin) deste Communicator
     * @param produced_type: Tipo de dado que o Component produz (aceita MSG_INTEREST)
     * @param required_type: Tipo de dado que o Component quer (aceita MSG_RESPONSE)
     */
    Communicator(IPC* ipc, uint16_t port, uint16_t produced_type, uint16_t required_type)
        : _ipc(ipc)
        , _port(port)
        , _produced_type(produced_type)
        , _required_type(required_type)
        , _running(true)
        , _session_key(0)
    {
        Debug::log("[Communicator] Created port=", _port,
                   " produced=0x", std::hex, _produced_type,
                   " required=0x", _required_type, std::dec);

        // Inicia thread que recebe do IPC
        _receiver_thread = std::thread(&Communicator::receiver_loop, this);
    }

    ~Communicator() {
        Debug::log("[Communicator] Destroying...");
        _running = false;

        // Acorda thread se estiver bloqueada na queue
        _queue_cv.notify_all();

        // Acorda thread se estiver bloqueada em IPC::receive_impl()
        if (_ipc) {
            _ipc->request_shutdown();
        }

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
     * Envia mensagem em broadcast
     * @param origin: Port de origem (usado para construir Address)
     * @param timestamp: Timestamp sincronizado
     * @param msg_type: Tipo da mensagem (MsgType)
     * @param data_type: Tipo de dado TEDS (uint16_t)
     * @param period: Período em microsegundos
     * @param session_key: Chave de sessão para MAC
     * @param msg: Objeto Message com payload (deve ter data() e size())
     * @return: true se enviou
     */
    template<typename Msg>
    bool send(uint16_t origin, uint64_t timestamp, MsgType msg_type,
              uint16_t data_type, uint32_t period, uint32_t session_key,
              const Msg& msg) {

        // Monta mensagem no wire:
        // Header: msg_type(1) + timestamp(8)
        // Payload: data_type(2) + period(4) + session_key(4) + msg_payload(variável)

        uint8_t buffer[MTU];
        uint16_t offset = 0;

        // Header
        Header hdr;
        hdr.msg_type = static_cast<uint8_t>(msg_type);
        hdr.timestamp = timestamp;

        std::memcpy(buffer + offset, &hdr, HEADER_SIZE);
        offset += HEADER_SIZE;

        // data_type (2 bytes)
        std::memcpy(buffer + offset, &data_type, sizeof(data_type));
        offset += sizeof(data_type);

        // period (4 bytes)
        std::memcpy(buffer + offset, &period, sizeof(period));
        offset += sizeof(period);

        // session_key (4 bytes)
        std::memcpy(buffer + offset, &session_key, sizeof(session_key));
        offset += sizeof(session_key);

        // msg payload
        uint16_t msg_size = static_cast<uint16_t>(msg.size());
        if (msg_size > 0 && msg.data() != nullptr) {
            if (offset + msg_size > MTU) {
                Debug::log("[Communicator] ERROR: message too large");
                return false;
            }
            std::memcpy(buffer + offset, msg.data(), msg_size);
            offset += msg_size;
        }

        // Constrói endereços: from = {MAC vazio, origin}, to = broadcast
        Address from(nullptr, origin);
        uint8_t bcast_mac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        Address to(bcast_mac, 0xFFFF);

        // Envia via IPC
        int result = _ipc->send_impl(from, to, buffer, offset);

        Debug::log("[Communicator] SEND type=", static_cast<int>(msg_type),
                   " data_type=0x", std::hex, data_type, std::dec,
                   " period=", period, "us",
                   " from port=", origin,
                   " total=", offset, " bytes");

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

        // Shutdown - não processa mais mensagens
        if (!_running) {
            return false;
        }

        // Pega da fila
        *msg = _queue.front();
        _queue.pop();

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

    uint16_t port() const { return _port; }

    uint64_t get_sync_timestamp_us() const {
        return _ipc->get_sync_timestamp_us();
    }

private:
    // =========================================================
    // Thread que recebe do IPC e coloca na fila
    // =========================================================
    void receiver_loop() {
        Debug::log("[Communicator] Receiver thread started");

        // Tamanho mínimo: Header + data_type + period + session_key
        constexpr unsigned int MIN_MSG_SIZE = HEADER_SIZE + sizeof(uint16_t) + sizeof(uint32_t) + sizeof(uint32_t);

        while (_running) {
            uint8_t buffer[MTU];
            Address from;

            // Bloqueia no IPC
            int size = _ipc->receive_impl(&from, buffer, MTU, _port);

            if (size <= 0) {
                if (!_running) break;
                continue;
            }

            // Verifica tamanho mínimo
            if (static_cast<unsigned int>(size) < MIN_MSG_SIZE) {
                Debug::log("[Communicator] Message too small (", size, " < ", MIN_MSG_SIZE, "), ignoring");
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

            // Extrai campos após o header
            uint16_t offset = HEADER_SIZE;

            // data_type (2 bytes)
            std::memcpy(&msg.data_type, buffer + offset, sizeof(msg.data_type));
            offset += sizeof(msg.data_type);

            // period (4 bytes)
            std::memcpy(&msg.period, buffer + offset, sizeof(msg.period));
            offset += sizeof(msg.period);

            // session_key (4 bytes)
            std::memcpy(&msg.session_key, buffer + offset, sizeof(msg.session_key));
            offset += sizeof(msg.session_key);

            // Payload restante
            msg.payload_size = static_cast<uint16_t>(size - offset);
            if (msg.payload_size > 0) {
                std::memcpy(msg.payload, buffer + offset, msg.payload_size);
            }

            Debug::log("[Communicator] RECV type=", static_cast<int>(msg.type),
                       " data_type=0x", std::hex, msg.data_type, std::dec,
                       " period=", msg.period, "us",
                       " from port=", from.port,
                       " payload=", msg.payload_size, " bytes");

            // Filtra mensagens por tipo e session_key
            bool accept = false;
            switch (msg.type) {
                case MSG_KEYDIST:
                    // Atualiza session_key e passa para Component
                    _session_key.store(msg.session_key);
                    Debug::log("[Communicator] Updated session_key=0x", std::hex, msg.session_key, std::dec);
                    accept = true;
                    break;
                case MSG_PTP:
                case MSG_SHUTDOWN:
                    accept = true;  // Sempre aceita controle
                    break;
                case MSG_INTEREST:
                    // Filtra por data_type E session_key
                    if (msg.data_type == _produced_type) {
                        uint32_t current_key = _session_key.load();
                        if (current_key == 0 || msg.session_key == current_key) {
                            accept = true;
                        } else {
                            Debug::log("[Communicator] SECURITY: rejected INTEREST with bad session_key=0x",
                                       std::hex, msg.session_key, " (expected 0x", current_key, ")", std::dec);
                        }
                    }
                    break;
                case MSG_RESPONSE:
                    // Filtra por data_type E session_key
                    if (msg.data_type == _required_type) {
                        uint32_t current_key = _session_key.load();
                        if (current_key == 0 || msg.session_key == current_key) {
                            accept = true;
                        } else {
                            Debug::log("[Communicator] SECURITY: rejected RESPONSE with bad session_key=0x",
                                       std::hex, msg.session_key, " (expected 0x", current_key, ")", std::dec);
                        }
                    }
                    break;
                default:
                    accept = true;  // Outros tipos desconhecidos
                    break;
            }

            if (!accept) {
                Debug::log("[Communicator] Filtered out: type=", static_cast<int>(msg.type),
                           " data_type=0x", std::hex, msg.data_type, std::dec);
                continue;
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
    // Membros
    // =========================================================
    IPC* _ipc;
    uint16_t _port;
    uint16_t _produced_type;   // Tipo que Component produz (filtra MSG_INTEREST)
    uint16_t _required_type;   // Tipo que Component quer (filtra MSG_RESPONSE)
    std::atomic<bool> _running;
    std::atomic<uint32_t> _session_key;  // Chave de sessão atual (atualizada por KEYDIST)

    // Fila de mensagens recebidas
    std::queue<QueuedMessage> _queue;
    mutable std::mutex _queue_mutex;
    std::condition_variable _queue_cv;

    // Thread que recebe do IPC
    std::thread _receiver_thread;
};

#endif // COMMUNICATOR_H