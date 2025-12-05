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
#include "debug.h"
#include "message.h"
#include "mock_ipc.h"
#include "communicator.h"

// Períodos padrão (em segundos) para facilitar GCD
namespace Period {
    // Conjunto único recomendado (P4): D1=4s, D2=6s, D3=8s, D4=9s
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
template<typename Channel>
class Component {
public:

    /**
     * Construtor
     * @param channel: Camada de comunicação (Protocol)
     * @param address: Endereço deste componente
     * @param origin: Identificador único deste componente
     * @param produced_type: Tipo único de dado que este componente PRODUZ
     * @param ipc: Ponteiro para MockIPC (será substituído pela IPC real depois)
     */
    Component(Channel *channel, Address address, uint32_t origin, uint16_t produced_type, MockIPC* ipc)
        : _channel(channel)
          , _address(address)
          , _origin(origin)
          , _produced_type(produced_type)
          , _running(true)
          , _gcd_period(0)
          , _periods_ptr(std::make_shared<PeriodList>())
          , _ipc(ipc)
    {
        Debug::log("[Component] Initialized with origin=", _origin);

        // Criar Communicator com _origin e ponteiro para IPC
        MockIPC::Address comm_address(_origin, _address.port);
        _communicator = std::make_unique<Communicator<MockIPC>>(_ipc, comm_address);
        Debug::log("[Component] Communicator created for origin=", _origin);

        // Iniciar listener thread (sempre ativa, ouve todas as mensagens)
        _listener_thread = std::thread(&Component::listener_thread, this);

        // Iniciar thread que envia respostas periódicas
        _responder_thread = std::thread(&Component::periodic_responder_thread, this);
    }

    ~Component() {
        Debug::log("[Component] Shutting down origin=", _origin);
        _running = false;

        // Enviar poison message para acordar listener thread
        send_shutdown_message();

        // Notificar receive_response() para sair
        _response_cv.notify_all();

        if (_listener_thread.joinable()) {
            _listener_thread.join();
        }

        if (_responder_thread.joinable()) {
            _responder_thread.join();
        }
    }

    /**
     * Declarar interesse em receber um tipo de dado
     * Envia interest UMA vez (broadcast)
     * @param type: Tipo de dado desejado
     * @param period_s: Período desejado em SEGUNDOS (convertido para us ao enviar)
     */
    void declare_interest(uint16_t type, uint32_t period_s) {

        const uint64_t now = get_timestamp_us();

        // Tratamos period_s como microssegundos (compatível com testes)
        const uint32_t period_us = period_s;

        Message<Channel> msg;
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<int> len_dist(8, 64);
        std::uniform_int_distribution<int> byte_dist(0, 255);
        int msg_len = len_dist(gen);
        std::vector<uint8_t> payload(static_cast<size_t>(msg_len));
        for (int i = 0; i < msg_len; ++i) payload[static_cast<size_t>(i)] = static_cast<uint8_t>(byte_dist(gen));
        std::memcpy(msg.data(), payload.data(), payload.size());
        msg.autosize(static_cast<unsigned int>(payload.size()));

        Debug::log("[", _origin, "→BCAST] INTEREST",
                   " timestamp=", now,
                   " type=0x", std::hex, type, std::dec,
                   " period=", period_s,
                   " payload size: ", payload.size());

        _channel->send(_address, now, type, period_s, _session_key, msg);
    }

    /**
     * Receber mensagem
     * Bloqueia até receber mensagem ou _running = false
     * @param msg: Ponteiro para armazenar a mensagem recebida (payload)
     * @return true se recebeu, false se component está parando
     */
    bool receive(Message<Channel> *msg) {
        if (!_running) {
            return false;
        }

        uint8_t buffer[1500];
        Address from;

        int size = _channel->receive_impl(&from, buffer, sizeof(buffer), _address.port);
        if (size <= 0) {
            return false;
        }

        // Deserializa os campos enviados pelo send (timestamp | type | period | payload)
        uint16_t offset = 0;

        uint64_t timestamp;
        std::memcpy(&timestamp, buffer + offset, sizeof(timestamp));
        offset += sizeof(timestamp);

        uint16_t type;
        std::memcpy(&type, buffer + offset, sizeof(type));
        offset += sizeof(type);

        uint32_t period;
        std::memcpy(&period, buffer + offset, sizeof(period));
        offset += sizeof(period);

        // O resto é o payload da Message
        uint16_t payload_size = static_cast<uint16_t>(size - offset);
        msg->set(buffer + offset, payload_size);

        Debug::log("[", from.port, "→", _origin, "] RECEIVED",
                   " timestamp=", timestamp,
                   " type=0x", std::hex, type, std::dec,
                   " period=", period,
                   " payload size: ", payload_size);

        return true;
    }

private:
    /**
     * Helper: formata MAC como string XX:XX:XX:XX:XX:XX
     */
    static std::string format_mac(const uint8_t* mac) {
        char buf[18];
        snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        return std::string(buf);
    }

    /**
     * Thread que envia respostas periódicas
     * Acorda a cada GCD e verifica para quem deve enviar resposta
     */
    void periodic_responder_thread() {
        Debug::log("[Component] Periodic responder thread started (GCD=",
                   _gcd_period, "us)");

        // Mapa local de controle de último envio por período
        std::map<uint32_t, uint64_t> last_sent_by_period;

        while (_running) {
            // Dorme pelo período GCD
            std::this_thread::sleep_for(std::chrono::microseconds(_gcd_period.load()));

            const uint64_t now = get_timestamp_us();

            // Snapshot lock-free da lista de períodos
            std::shared_ptr<PeriodList> periods = std::atomic_load(&_periods_ptr);

            if (!periods || periods->empty()) {
                continue; // nada a enviar
            }

            // Para cada período de interesse, decide se envia nesta batida
            for (uint32_t period_us : *periods) {
                uint64_t &last = last_sent_by_period[period_us];
                if (now - last < period_us) {
                    continue;
                }

                // Produzir valor
                if (!_producer) {
                    continue; // sem produtor definido
                }
                uint8_t value[ResponseMessage::MAX_VALUE_SIZE];
                uint16_t value_size = 0;
                _producer(value, value_size);

                // Gerar MAC real para response
                const uint32_t mac = MACGenerator::generate_response_mac(_origin,
                                                                         now,
                                                                         _produced_type,
                                                                         value,
                                                                         value_size,
                                                                         _session_key);
                ResponseMessage resp(_origin,
                                     now,
                                     _produced_type,
                                     value,
                                     value_size,
                                     mac);

                // Serializar ResponseMessage (sem wrapper)
                uint8_t buffer[ResponseMessage::MAX_VALUE_SIZE + 100];
                const uint16_t resp_size = resp.serialize(buffer);

                // Broadcast global
                typename Channel::NIC_Address broadcast_mac;
                broadcast_mac.bytes = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
                Address broadcast_addr(broadcast_mac, 0xFF);

                // Enviar RESPONSE por broadcast
                _channel->send_impl(_address, broadcast_addr, buffer, resp_size);

                // Atualiza controle local
                last = now;

                Debug::log("[", _origin, "→BCAST] RESPONSE",
                           " type=0x", std::hex, _produced_type, std::dec,
                           " value_size=", value_size, " bytes");
            }
        }

        Debug::log("[Component] Periodic responder thread stopped");
    }


    /**
     * Thread que escuta TODAS as mensagens (interests + responses)
     * - MSG_INTEREST → registra (detecta duplicatas)
     * - MSG_RESPONSE → adiciona à fila
     * - MSG_SHUTDOWN → sai
     */
    void listener_thread() {
        Debug::log("[Component] Listener thread started");

        while (_running) {
            uint8_t buffer[1500]; // Receive into raw buffer
            Address from;

            // Bloquear até receber mensagem (SEM timeout - acorda com poison message)
            int size = _channel->receive_impl(&from, buffer, sizeof(buffer), _address.port);

            if (size <= 0) continue;

            // Primeiro, tentar desserializar como wrapper Message
            Message msg;
            msg.deserialize(buffer);

            bool handled = false;

            if (msg.msg_type == MSG_SHUTDOWN) {
                Debug::log("[Component] Received shutdown signal");
                break; // Sai do loop
            } else if (msg.msg_type == MSG_INTEREST) {
                // Deserializar interesse do payload do wrapper
                InterestMessage interest;
                interest.deserialize(msg.payload);

                // Copy type from packed struct BEFORE using it
                uint16_t interest_type;
                std::memcpy(&interest_type, &interest.type, sizeof(uint16_t));

                // Segurança (MAC/PTP) é tratada no Protocol; não validar aqui

                // Verificar se produzimos este tipo
                if (interest_type == _produced_type) {
                    // Adicionar período na lista (snapshot lock-free)
                    uint32_t per;
                    std::memcpy(&per, &interest.period, sizeof(uint32_t));

                    auto cur = std::atomic_load(&_periods_ptr);
                    auto next = std::make_shared<PeriodList>(*cur);
                    next->push_back(per);
                    std::atomic_store(&_periods_ptr, next);

                    recalculate_gcd();

                    uint32_t org;
                    std::memcpy(&org, &interest.origin, sizeof(uint32_t));
                    Debug::log("[", org, "→", _origin, "] INTEREST",
                              " type=0x", std::hex, interest_type, std::dec,
                              " period=", per, "us - ACCEPTED (total=", next->size(), ")");
                }
                handled = true;
            } else if (msg.msg_type == MSG_RESPONSE) {
                // Resposta via wrapper → empilha payload
                SerializedResponse ser_resp;
                ser_resp.size = msg.size;
                std::memcpy(ser_resp.buffer, msg.payload, msg.size);
                {
                    std::lock_guard<std::mutex> lock(_response_queue_mutex);
                    _response_queue.push(ser_resp);
                }
                _response_cv.notify_one();
                handled = true;
            }

            if (handled) {
                continue;
            }

            // Sem wrapper: tentar interpretar como InterestMessage crua
            if (static_cast<uint16_t>(size) == InterestMessage::serialized_size()) {
                InterestMessage interest;
                interest.deserialize(buffer);

                uint16_t interest_type;
                std::memcpy(&interest_type, &interest.type, sizeof(uint16_t));

                if (interest_type == _produced_type) {
                    uint32_t per;
                    std::memcpy(&per, &interest.period, sizeof(uint32_t));

                    auto cur = std::atomic_load(&_periods_ptr);
                    auto next = std::make_shared<PeriodList>(*cur);
                    next->push_back(per);
                    std::atomic_store(&_periods_ptr, next);

                    recalculate_gcd();

                    uint32_t org;
                    std::memcpy(&org, &interest.origin, sizeof(uint32_t));
                    Debug::log("[", org, "→", _origin, "] INTEREST(raw)",
                              " type=0x", std::hex, interest_type, std::dec,
                              " period=", per, "us - ACCEPTED (total=", next->size(), ")");
                }
                continue;
            }

            // Sem wrapper: tentar interpretar como ResponseMessage crua
            if (static_cast<uint16_t>(size) >= ResponseMessage::min_serialized_size()) {
                SerializedResponse ser_resp;
                ser_resp.size = static_cast<uint16_t>(size);
                std::memcpy(ser_resp.buffer, buffer, ser_resp.size);
                {
                    std::lock_guard<std::mutex> lock(_response_queue_mutex);
                    _response_queue.push(ser_resp);
                }
                _response_cv.notify_one();
                continue;
            }
            // Ignorar outros tipos de mensagem
        }

        Debug::log("[Component] Listener thread stopped");
    }

    /**
     * Envia mensagem de shutdown para si mesmo
     * Usado para acordar listener thread no destructor
     */
    void send_shutdown_message() {
        Message msg;
        msg.msg_type = MSG_SHUTDOWN;
        msg.origin = _origin;
        msg.size = 0;

        uint8_t buffer[64];
        uint16_t size = msg.serialize(buffer);

        Debug::log("[Component] Sending shutdown message to self");

        // Enviar para si mesmo
        _channel->send_impl(_address, _address, buffer, size);
    }

    /**
     * Recalcula o GCD de todos os períodos de interesse
     * Atualiza _gcd_period
     */
    void recalculate_gcd() {
        auto periods = std::atomic_load(&_periods_ptr);
        if (!periods || periods->empty()) {
            _gcd_period = 1000; // 1ms padrão
        } else {
            _gcd_period = calculate_gcd(*periods);
        }
        Debug::log("[Component] Recalculated GCD period: ", _gcd_period, "us");
    }

    /**
     * Calcula o GCD (Greatest Common Divisor) de um vetor de valores
     */
    uint32_t calculate_gcd(const std::vector<uint32_t> &values) const {
        if (values.empty()) return 1000;

        uint32_t result = values[0];
        for (size_t i = 1; i < values.size(); i++) {
            result = gcd(result, values[i]);
        }
        return result;
    }

    /**
     * Calcula o GCD de dois números usando algoritmo de Euclides
     */
    uint32_t gcd(uint32_t a, uint32_t b) const {
        return b == 0 ? a : gcd(b, a % b);
    }

private:
    uint32_t _origin;
    uint16_t _produced_type; // Único tipo produzido por este componente
    uint32_t _session_key = 0;   // Chave de sessão para MAC

    // Lista de períodos de interesse (snapshot atômica)
    std::shared_ptr<PeriodList> _periods_ptr;

    // Threads
    std::thread _listener_thread;
    std::thread _responder_thread;
    std::atomic<bool> _running;
    std::atomic<uint32_t> _gcd_period; // Período atual em us

    // IPC e Communicator
    MockIPC* _ipc;
    std::unique_ptr<Communicator<MockIPC>> _communicator;
};

#endif // COMPONENT_H
