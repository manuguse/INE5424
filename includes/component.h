#ifndef COMPONENT_H
#define COMPONENT_H

#include <map>
#include <vector>
#include <thread>
#include <mutex>
#include <atomic>
#include <chrono>
#include <random>
#include <memory>
#include <functional>
#include "debug.h"
#include "message.h"
#include "ipc.h"
#include "communicator.h"

// Períodos padrão (em segundos)
namespace Period {

    const uint32_t D1 = 4;  // segundos
    const uint32_t D2 = 6;  // segundos
    const uint32_t D3 = 8;  // segundos
    const uint32_t D4 = 9;  // segundos
}

// Tipos de dados de exemplo (IEEE 1451 TEDS)
namespace DataType {
    const uint16_t TEMPERATURE = 0x0001;
    const uint16_t PRESSURE = 0x0002;
    const uint16_t SPEED = 0x0003;
    const uint16_t POSITION = 0x0004;
    const uint16_t ACCELERATION = 0x0005;
    const uint16_t VOLTAGE = 0x0006;
}

/**
 * Component - Abstração para Time-Triggered Publish-Subscribe
 *
 * Esconde a complexidade de:
 * - Threads periódicas
 * - Cálculo de GCD
 * - Envio de respostas periódicas
 * - Recepção de interesses
 *
 * Usuário apenas define:
 * - Produz um único tipo de dado (definido no construtor)
 * - declare_interest(type, period): tipos que quer receber
 */
template <typename Channel>
class Component {
public:

    /**
     * Construtor
     * @param origin: Identificador único deste componente (port)
     * @param produced_type: Tipo único de dado que este componente PRODUZ
     * @param required_type: Tipo único de dado que este componente QUER
     * @param ipc: Ponteiro para IPC
     */
    Component(uint16_t origin, uint16_t produced_type, uint16_t required_type, IPC* ipc)
        : _origin(origin)
        , _produced_type(produced_type)
        , _required_type(required_type)
        , _ipc(ipc)
    {
        Debug::log("[Component] Initialized with origin=", _origin,
                   " produced=0x", std::hex, _produced_type,
                   " required=0x", _required_type, std::dec);

        // Criar Communicator com origin e tipos para filtragem
        _communicator = std::make_unique<Communicator<IPC>>(_ipc, _origin, _produced_type, _required_type);
        Debug::log("[Component] Communicator created for origin=", _origin);

        // Iniciar listener thread (sempre ativa, ouve todas as mensagens)
        _listener_thread = std::thread(&Component::listener_thread, this);

        // Iniciar thread que envia respostas periódicas
        _responder_thread = std::thread(&Component::periodic_responder_thread, this);
    }

    ~Component() {
        Debug::log("[Component] Shutting down origin=", _origin);
        _running = false;

        // Enviar shutdown para acordar listener thread
        send_shutdown_message();

        if (_listener_thread.joinable()) {
            _listener_thread.join();
        }

        if (_responder_thread.joinable()) {
            _responder_thread.join();
        }
    }

    enum MsgType : uint8_t {
        MSG_RESPONSE     = 0x00,
        MSG_INTEREST     = 0x01,
        MSG_PTP          = 0x02,
        MSG_KEYDIST      = 0x03,
        MSG_SHUTDOWN     = 0xFF
    };

    /**
     * Declarar interesse em receber dados do tipo requerido
     * Envia interest (broadcast) e registra período para reenvio após KEYDIST
     * @param period_s: Período desejado em SEGUNDOS
     */
    void declare_interest(uint32_t period_s) {
        const uint64_t now = get_sync_timestamp_us();

        // Converte segundos para microssegundos
        const uint32_t period_us = period_s * 1000000;

        // Registrar período para reenvio após KEYDIST
        _declared_period_us.store(period_us);

        // Cria Message com dado aleatório
        uint32_t random_value = static_cast<uint32_t>(now & 0xFFFFFFFF);
        Message<Channel> msg;
        msg.set(&random_value, sizeof(random_value));

        Debug::log("[", _origin, "→BCAST] INTEREST",
                   " timestamp=", now,
                   " type=0x", std::hex, _required_type, std::dec,
                   " period=", period_us, "us");

        _communicator->send(_origin, now, MSG_INTEREST, _required_type, period_us, _session_key, msg);
    }

    /**
     * Enviar resposta com dados aleatórios
     */
    void send_response() {
        const uint64_t now = get_sync_timestamp_us();

        // Gera dado aleatório
        uint32_t random_value = static_cast<uint32_t>(now & 0xFFFFFFFF);

        // Cria Message com o valor
        Message<Channel> msg;
        msg.set(&random_value, sizeof(random_value));

        Debug::log("[", _origin, "→BCAST] RESPONSE",
                   " timestamp=", now,
                   " type=0x", std::hex, _produced_type, std::dec,
                   " size=", msg.size(), " bytes");

        _communicator->send(_origin, now, MSG_RESPONSE, _produced_type, 0, _session_key, msg);
    }

    /**
     * Processa uma mensagem RESPONSE recebida
     * Faz logs detalhados e descarta os dados
     * Chamado pelo listener_thread quando recebe MSG_RESPONSE
     *
     * @param msg: Mensagem recebida do Communicator
     * @return true se processou com sucesso
     */
    bool receive(const typename Communicator<IPC>::QueuedMessage& msg) {
        const uint64_t now = get_sync_timestamp_us();
        const int64_t latency = static_cast<int64_t>(now) - static_cast<int64_t>(msg.timestamp);

        Debug::log("========== RESPONSE RECEIVED ==========");
        Debug::log("  Receiver (this):    origin=", _origin);
        Debug::log("  Sender:             port=", msg.from.port);
        Debug::log("  Timestamp (msg):    ", msg.timestamp, " us");
        Debug::log("  Timestamp (now):    ", now, " us");
        Debug::log("  Latency:            ", latency, " us");
        Debug::log("  Data type:          0x", std::hex, msg.data_type, std::dec);
        Debug::log("  Session key:        ", msg.session_key);
        Debug::log("  Payload size:       ", msg.payload_size, " bytes");
        Debug::log("========================================");

        // Dados descartados propositalmente
        return true;
    }

private:

    /**
     * Thread que envia respostas periódicas
     * Acorda a cada GCD e envia RESPONSE se há interesses registrados
     *
     * Responsabilidades:
     * 1. Verificar flag _resend_interests e reenviar se necessário
     * 2. Chamar expire_old_interests() para remover interesses expirados
     * 3. Enviar RESPONSE a cada GCD (se há interesses)
     */
    void periodic_responder_thread() {
        Debug::log("[Component] Periodic responder thread started (GCD=",
                   _gcd_period.load(), "us)");

        while (_running) {
            // Dorme pelo período GCD
            uint32_t sleep_time = _gcd_period.load();
            if (sleep_time == 0) sleep_time = 1000000; // 1s padrão
            std::this_thread::sleep_for(std::chrono::microseconds(sleep_time));

            if (!_running) break;

            const uint64_t now = get_sync_timestamp_us();

            // 1. Verificar se precisa reenviar interesse (após KEYDIST)
            if (_resend_interests.exchange(false)) {
                resend_interest();
            }

            // 2. Expirar interesses antigos (10 segundos)
            expire_old_interests(now);

            // 3. Verificar se há interesses registrados
            bool has_interests = false;
            {
                std::lock_guard<std::mutex> lock(_interest_mutex);
                has_interests = !_interest_records.empty();
            }

            if (!has_interests) {
                continue; // ninguém interessado no que produzimos
            }

            // 4. Enviar RESPONSE a cada GCD
            send_response();
        }

        Debug::log("[Component] Periodic responder thread stopped");
    }

    /**
     * Reenvia o interesse declarado com período aleatório
     * Chamado após receber KEYDIST com nova session_key
     */
    void resend_interest() {
        // Se não declarou interesse (period == 0), não faz nada
        if (_declared_period_us.load() == 0) {
            return;
        }

        // Escolhe período aleatório dentre os valores de Period
        static const uint32_t periods[] = { Period::D1, Period::D2, Period::D3, Period::D4 };
        uint32_t period_s = periods[std::rand() % 4];

        Debug::log("[Component] Resending interest after KEYDIST: type=0x",
                   std::hex, _required_type, std::dec, " period=", period_s, "s");

        declare_interest(period_s);
    }


    /**
     * Thread que escuta mensagens do Communicator e processa
     * - MSG_SHUTDOWN → para as threads
     * - MSG_KEYDIST  → atualiza session_key, sinaliza reenvio de interests
     * - MSG_INTEREST → registra período (se for pro nosso data_type)
     * - MSG_RESPONSE → chama receive() para processar (log e descarta dados)
     */
    void listener_thread() {
        Debug::log("[Component] Listener thread started for origin=", _origin);

        while (_running) {
            // Recebe mensagem do Communicator
            typename Communicator<IPC>::QueuedMessage qmsg;
            if (!_communicator->receive(&qmsg)) {
                if (!_running) break;
                continue;
            }

            // 1. SHUTDOWN - para tudo
            if (qmsg.type == Communicator<IPC>::MSG_SHUTDOWN) {
                Debug::log("[Component] Received SHUTDOWN signal");
                _running = false;
                break;
            }

            // 2. KEYDIST - atualiza session_key e sinaliza reenvio de interests
            if (qmsg.type == Communicator<IPC>::MSG_KEYDIST) {
                uint32_t old_key = _session_key.load();
                _session_key.store(qmsg.session_key);
                _resend_interests.store(true);

                Debug::log("[Component] KEYDIST: session_key ",
                           old_key, " → ", qmsg.session_key);
                continue;
            }

            // 3. MSG_PTP - atualiza offset de tempo (vem do Gateway via IPC)
            if (qmsg.type == Communicator<IPC>::MSG_PTP) {
                // Payload contém int64_t offset
                if (qmsg.payload_size >= sizeof(int64_t)) {
                    int64_t offset;
                    std::memcpy(&offset, qmsg.payload, sizeof(offset));
                    _ptp_offset_us.store(offset);
                    Debug::log("[Component] PTP offset updated: ", offset, "us");
                }
                continue;
            }

            // Nota: verificação de session_key é feita no Communicator

            // 4. INTEREST para o tipo que produzimos
            if (qmsg.type == Communicator<IPC>::MSG_INTEREST) {
                if (qmsg.data_type == _produced_type) {
                    register_interest(qmsg.period, qmsg.timestamp);

                    Debug::log("[", qmsg.from.port, "→", _origin, "] INTEREST",
                               " data_type=0x", std::hex, qmsg.data_type, std::dec,
                               " period=", qmsg.period, "us - ACCEPTED");
                }
                continue;
            }

            // 5. RESPONSE - processa diretamente via receive()
            if (qmsg.type == Communicator<IPC>::MSG_RESPONSE) {
                receive(qmsg);
                continue;
            }

        }

        Debug::log("[Component] Listener thread stopped");
    }

    /**
     * Registra um interesse recebido (atualiza ou adiciona)
     */
    void register_interest(uint32_t period, uint64_t timestamp) {
        std::lock_guard<std::mutex> lock(_interest_mutex);

        // Procura se já existe esse período
        for (auto& record : _interest_records) {
            if (record.period == period) {
                record.last_interest_ts = timestamp;
                return;
            }
        }

        // Novo período
        InterestRecord record;
        record.period = period;
        record.last_interest_ts = timestamp;
        _interest_records.push_back(record);

        // Recalcula GCD
        recalculate_gcd_locked();
    }

    /**
     * Remove interesses expirados (envelhecimento)
     * Chamado pela thread de envio antes de enviar respostas
     */
    void expire_old_interests(uint64_t now) {
        std::lock_guard<std::mutex> lock(_interest_mutex);

        auto it = _interest_records.begin();
        while (it != _interest_records.end()) {
            if (now - it->last_interest_ts > INTEREST_TIMEOUT_US) {
                Debug::log("[Component] Interest expired: period=", it->period, "us");
                it = _interest_records.erase(it);
            } else {
                ++it;
            }
        }

        // Recalcula GCD se mudou
        recalculate_gcd_locked();
    }

    /**
     * Recalcula GCD (versão que assume lock já adquirido)
     */
    void recalculate_gcd_locked() {
        if (_interest_records.empty()) {
            _gcd_period.store(1000000);  // 1s padrão quando sem interesses
            return;
        }

        uint32_t result = _interest_records[0].period;
        for (size_t i = 1; i < _interest_records.size(); i++) {
            result = gcd(result, _interest_records[i].period);
        }
        _gcd_period.store(result);

        Debug::log("[Component] GCD recalculated: ", result, "us");
    }

    /**
     * Envia mensagem de shutdown para acordar o Communicator
     */
    void send_shutdown_message() {
        Debug::log("[Component] Sending shutdown message");
        _communicator->shutdown();
    }

    /**
     * Calcula o GCD de dois números usando algoritmo de Euclides
     */
    uint32_t gcd(uint32_t a, uint32_t b) const {
        return b == 0 ? a : gcd(b, a % b);
    }

private:
    // =========================================================
    // Constantes
    // =========================================================
    static constexpr uint64_t INTEREST_TIMEOUT_US = 10000000; // 10 segundos

    // =========================================================
    // Identificação
    // =========================================================
    uint16_t _origin;
    uint16_t _produced_type;        // Único tipo produzido por este componente
    uint16_t _required_type;        // Único tipo requerido por este componente
    std::atomic<uint32_t> _session_key{0};  // Chave de sessão para MAC
    std::atomic<int64_t> _ptp_offset_us{0}; // Offset PTP em microsegundos (recebido do Gateway)

    /**
     * Retorna timestamp sincronizado via PTP (em microsegundos)
     * local_time + ptp_offset = synchronized_time
     */
    uint64_t get_sync_timestamp_us() const {
        auto local_ts = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        return static_cast<uint64_t>(local_ts + _ptp_offset_us.load());
    }

    // =========================================================
    // Controle de Interesses Recebidos (para envio de respostas)
    // Registra períodos pedidos por outros Components
    // =========================================================
    struct InterestRecord {
        uint32_t period;            // Período em us
        uint64_t last_interest_ts;  // Último timestamp de interest recebido
    };
    std::vector<InterestRecord> _interest_records;
    std::mutex _interest_mutex;

    // =========================================================
    // Período declarado (para reenvio após KEYDIST)
    // =========================================================
    std::atomic<uint32_t> _declared_period_us{0};   // Período em us (0 = não declarou)

    // =========================================================
    // Threads e controle
    // =========================================================
    std::thread _listener_thread;
    std::thread _responder_thread;
    std::atomic<bool> _running{true};
    std::atomic<bool> _resend_interests{false};  // Sinaliza reenvio de interests
    std::atomic<uint32_t> _gcd_period{1000000};     // Período GCD em us, 1s por padrão

    // =========================================================
    // IPC e Communicator
    // =========================================================
    IPC* _ipc;
    std::unique_ptr<Communicator<IPC>> _communicator;
};

#endif // COMPONENT_H
