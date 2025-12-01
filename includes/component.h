#ifndef COMPONENT_H
#define COMPONENT_H

#include <functional>
#include <map>
#include <vector>
#include <queue>
#include <thread>
#include <mutex>
#include <atomic>
#include <chrono>
#include <algorithm>
#include <condition_variable>
#include <iostream>
#include "debug.h"
#include "message.h"
#include "interest_message.h"
#include "response_message.h"
#include "join_message.h"            // P6
#include "key_distribution_message.h" // P6
#include "mac_generator.h"           // P6
#include "group_manager.h"           // P6

// Períodos padrão para facilitar GCD
namespace Period {
    // Inter-VM (raw socket) - microsegundos
    const uint32_t INTER_VM_10MS = 10000;
    const uint32_t INTER_VM_20MS = 20000;
    const uint32_t INTER_VM_50MS = 50000;
    const uint32_t INTER_VM_100MS = 100000;

    // Intra-VM (shared memory) - microsegundos
    const uint32_t INTRA_VM_1MS = 1000;
    const uint32_t INTRA_VM_2MS = 2000;
    const uint32_t INTRA_VM_5MS = 5000;
    const uint32_t INTRA_VM_10MS = 10000;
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
 * - can_produce(type, callback): tipos que este componente pode produzir
 * - declare_interest(type, period, TI, TF): tipos que quer receber
 */
template<typename Channel>
class Component {
public:
    // Callback para produzir um dado
    // Assinatura: void callback(uint8_t* value_out, uint16_t& size_out)
    typedef std::function<void(uint8_t *, uint16_t &)> ProducerCallback;

    typedef typename Channel::Address Address;

private:
    // Estrutura para armazenar informações de um interesse recebido
    struct Interest {
        uint32_t seq_num; // seq_num do interest original
        uint32_t requester; // quem pediu
        uint8_t requester_mac[6]; // MAC completo do requester
        uint32_t period; // período desejado (us)
        uint64_t TI; // tempo de início
        uint64_t TF; // tempo de fim
        uint64_t last_sent; // último timestamp de envio

        Interest(uint32_t seq, uint32_t req, const uint8_t *mac, uint32_t per, uint64_t ti, uint64_t tf)
            : seq_num(seq), requester(req), period(per), TI(ti), TF(tf), last_sent(0) {
            std::memcpy(requester_mac, mac, 6);
        }
    };

public:
    /**
     * Construtor
     * @param channel: Camada de comunicação (Protocol)
     * @param address: Endereço deste componente
     * @param origin: Identificador único deste componente
     */
    Component(Channel *channel, Address address, uint32_t origin)
        : _channel(channel)
          , _address(address)
          , _origin(origin)
          , _next_interest_seq(1)
          , _next_response_seq(1)
          , _running(true)
          , _gcd_period(1000) // 1ms padrão
    {
        Debug::log("[Component] Initialized with origin=", _origin);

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
     * Declarar que este componente pode produzir um tipo de dado
     * @param type: Tipo de dado (IEEE 1451 TEDS code)
     * @param producer: Callback que gera o dado quando chamado
     */
    void can_produce(uint16_t type, ProducerCallback producer) {
        std::lock_guard<std::mutex> lock(_producers_mutex);
        _producers[type] = producer;
        Debug::log("[Component] Registered producer for type=0x", std::hex, type, std::dec);
    }

    /**
     * Declarar interesse em receber um tipo de dado
     * Envia interest 3x com 1s de intervalo para garantir delivery
     * @param type: Tipo de dado desejado
     * @param period_us: Período desejado em microsegundos
     * @param TI: Tempo de início (us desde epoch)
     * @param TF: Tempo de fim (us desde epoch)
     */
    void declare_interest(uint16_t type, uint32_t period_us, uint64_t TI, uint64_t TF) {
        Debug::log("[Component] Declaring interest: type=0x", std::hex, type, std::dec,
                   " period=", period_us, "us TI=", TI, " TF=", TF);

        // Thread temporária: envia o mesmo interest 3x
        std::thread([this, type, period_us, TI, TF]() {
            for (int i = 0; i < 3 && _running; ++i) {
                const uint64_t now = _channel->get_sync_timestamp_us();

                // Sequence do interest (atomic por componente)
                const uint32_t seq =
                        _next_interest_seq.fetch_add(1, std::memory_order_relaxed);

                // Nosso MAC completo (requester)
                const auto &mac_array = _address.paddr.bytes;

                // P6: Gerar MAC se tiver session_key
                uint32_t session_key = _channel->get_group_manager().get_session_key();
                uint32_t mac = 0;

                if (session_key != 0) {
                    mac = MACGenerator::generate_interest_mac(
                        _origin, now, type, period_us, TI, TF, session_key
                    );
                }

                Debug::log("[", _origin, "→BCAST] INTEREST seq=", seq,
                          " type=0x", std::hex, type, std::dec,
                          " period=", period_us, "us TI=", TI, " TF=", TF,
                          " mac=0x", std::hex, mac, std::dec);

                // Criar mensagem de interesse com seq + MAC
                InterestMessage interest(seq,
                                         _origin,
                                         mac_array.data(), // MAC do requester
                                         now,
                                         type,
                                         period_us,
                                         TI,
                                         TF,
                                         mac);  // P6: MAC adicionado

                // Serializar InterestMessage
                uint8_t buffer[InterestMessage::serialized_size()];
                interest.serialize(buffer);

                // Criar Message wrapper
                Message msg;
                msg.msg_type = MSG_INTEREST;
                msg.origin = _origin;
                msg.set_payload(buffer, InterestMessage::serialized_size());

                // Endereço de broadcast: usar global broadcast para comunicação inter-VM
                // Global broadcast (FF:FF:FF:FF:FF:FF) é aceito por RawSocketEngine
                typename Channel::NIC_Address broadcast_mac;
                broadcast_mac.bytes = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
                Address broadcast_addr(broadcast_mac, 0xFF);

                // Serializar Message para envio
                uint8_t send_buffer[1500];
                uint16_t send_size = msg.serialize(send_buffer);

                // Enviar via broadcast
                _channel->send_impl(_address, broadcast_addr, send_buffer, send_size);

                Debug::log("[Component] Sent interest seq=", seq,
                           " (", (i + 1), "/3)");

                if (i < 2) {
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                }
            }
        }).detach(); // Thread temporária, morre automaticamente
    }


    /**
     * Receber uma resposta da fila (populated pela listener thread)
     * Bloqueia até ter response disponível ou _running = false
     * @param response: Ponteiro para armazenar a resposta recebida
     * @return true se recebeu, false se component está parando
     */
    bool receive_response(ResponseMessage *response) {
        std::unique_lock<std::mutex> lock(_response_queue_mutex);

        // Espera até ter response na fila ou _running = false
        _response_cv.wait(lock, [this] { return !_response_queue.empty() || !_running; });

        if (!_running) {
            return false; // Component está parando
        }

        // Pegar buffer serializado da fila (SAFE: não é packed struct)
        SerializedResponse ser_resp = _response_queue.front();
        _response_queue.pop();

        lock.unlock();  // Liberar mutex antes de deserializar

        // Deserializar DEPOIS do pop (única cópia necessária)
        response->deserialize(ser_resp.buffer);

        // Log com memcpy para leitura segura de packed struct
        uint32_t resp_seq, int_seq, resp_origin;
        uint16_t resp_type, value_sz;
        uint64_t resp_ts;
        uint32_t received_mac;
        std::memcpy(&resp_seq, &response->seq_num, sizeof(uint32_t));
        std::memcpy(&int_seq, &response->interest_seq, sizeof(uint32_t));
        std::memcpy(&resp_origin, &response->origin, sizeof(uint32_t));
        std::memcpy(&resp_type, &response->type, sizeof(uint16_t));
        std::memcpy(&resp_ts, &response->timestamp, sizeof(uint64_t));
        std::memcpy(&value_sz, &response->value_size, sizeof(uint16_t));
        std::memcpy(&received_mac, &response->mac, sizeof(uint32_t));

        // P6: Validar MAC se tiver session_key
        uint32_t session_key = _channel->get_group_manager().get_session_key();
        if (session_key != 0) {
            bool valid = MACGenerator::verify_mac(
                resp_origin,
                resp_ts,
                resp_type,
                response->value,
                value_sz,
                received_mac,
                session_key
            );

            if (!valid) {
                Debug::log("[Component] INVALID MAC in RESPONSE from origin=", resp_origin, " - DROPPED");
                return receive_response(response);  // Tenta próxima mensagem recursivamente
            }
        }

        Debug::log("[", resp_origin, "→", _origin, "] RESPONSE RECEIVED seq=", resp_seq,
                  " interest_seq=", int_seq,
                  " type=0x", std::hex, resp_type, std::dec);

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

        while (_running) {
            // Dorme pelo período GCD
            std::this_thread::sleep_for(
                std::chrono::microseconds(_gcd_period.load()));

            const uint64_t now = _channel->get_sync_timestamp_us();

            // Para cada tipo que produzimos
            std::lock_guard<std::mutex> plock(_producers_mutex);
            for (auto &[type, callback]: _producers) {
                std::lock_guard<std::mutex> ilock(_interests_mutex);

                auto it_type = _interests.find(type);
                if (it_type == _interests.end()) {
                    continue;
                }

                for (auto &interest: it_type->second) {
                    // Verificar janela temporal TI–TF
                    if (now < interest.TI || now > interest.TF) {
                        continue;
                    }

                    const uint64_t elapsed = now - interest.last_sent;
                    if (elapsed < interest.period) {
                        continue; // ainda não é hora de enviar
                    }

                    // Hora de enviar
                    uint8_t value[ResponseMessage::MAX_VALUE_SIZE];
                    uint16_t value_size = 0;
                    callback(value, value_size);

                    // Sequence da response + liga com o interest original
                    const uint32_t resp_seq =
                            _next_response_seq.fetch_add(1, std::memory_order_relaxed);

                    // P6: Gerar MAC se tiver session_key
                    uint32_t session_key = _channel->get_group_manager().get_session_key();
                    uint32_t mac = 0;

                    if (session_key != 0) {
                        mac = MACGenerator::generate_response_mac(
                            _origin, now, type, value, value_size, session_key
                        );
                    }

                    ResponseMessage resp(resp_seq,
                                         interest.seq_num, // interest_seq
                                         _origin, // origin (quem responde)
                                         now,
                                         type,
                                         value,
                                         value_size,
                                         mac);  // P6: MAC adicionado

                    // Serializar ResponseMessage
                    uint8_t buffer[ResponseMessage::MAX_VALUE_SIZE + 100];
                    const uint16_t resp_size = resp.serialize(buffer);

                    // Empacotar em Message
                    Message msg;
                    msg.msg_type = MSG_RESPONSE;
                    msg.origin = _origin;
                    msg.set_payload(buffer, resp_size);

                    // Destino UNICAST: MAC do requester
                    typename Channel::NIC_Address dest_mac = _address.paddr;
                    std::memcpy(dest_mac.bytes.data(), // sobrescreve MAC
                                interest.requester_mac,
                                6);

                    // Address(dest_mac) → porta = especialização (último byte do MAC)
                    Address dest_addr(dest_mac);

                    // Serializar Message
                    uint8_t send_buffer[1500];
                    const uint16_t send_size = msg.serialize(send_buffer);

                    // Enviar UNICAST para o requester
                    _channel->send_impl(_address, dest_addr, send_buffer, send_size);

                    // Atualiza timestamp de envio
                    interest.last_sent = now;

                    // Logs limpos: SENDER→DEST
                    Debug::log("[", _origin, "→", interest.requester, "] RESPONSE seq=", resp_seq,
                              " interest_seq=", interest.seq_num,
                              " type=0x", std::hex, type, std::dec,
                              " value_size=", value_size, " bytes");
                }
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

            // Deserialize buffer into Message
            Message msg;
            msg.deserialize(buffer);

            // Processar mensagem baseado no tipo
            if (msg.msg_type == MSG_SHUTDOWN) {
                Debug::log("[Component] Received shutdown signal");
                break; // Sai do loop
            } else if (msg.msg_type == MSG_INTEREST) {
                // Deserializar interesse
                InterestMessage interest;
                interest.deserialize(msg.payload);

                // Copy type from packed struct BEFORE using it
                uint16_t interest_type;
                std::memcpy(&interest_type, &interest.type, sizeof(uint16_t));

                // P6: Validar MAC se tiver session_key
                uint32_t session_key = _channel->get_group_manager().get_session_key();
                if (session_key != 0) {
                    uint32_t origin, period;
                    uint64_t interest_timestamp, ti, tf;
                    uint32_t received_mac;
                    std::memcpy(&origin, &interest.origin, sizeof(uint32_t));
                    std::memcpy(&interest_timestamp, &interest.timestamp, sizeof(uint64_t));
                    std::memcpy(&period, &interest.period, sizeof(uint32_t));
                    std::memcpy(&ti, &interest.TI, sizeof(uint64_t));
                    std::memcpy(&tf, &interest.TF, sizeof(uint64_t));
                    std::memcpy(&received_mac, &interest.mac, sizeof(uint32_t));

                    bool valid = MACGenerator::generate_interest_mac(
                        origin, interest_timestamp, interest_type, period, ti, tf, session_key
                    ) == received_mac;

                    if (!valid) {
                        Debug::log("[Component] INVALID MAC in INTEREST from origin=", origin, " - DROPPED");
                        continue;  // Descarta mensagem
                    }
                }

                // Verificar se produzimos este tipo
                std::lock_guard<std::mutex> lock(_producers_mutex);
                if (_producers.find(interest_type) != _producers.end()) {
                    std::lock_guard<std::mutex> ilock(_interests_mutex);

                    auto &interests = _interests[interest_type];

                    // Copy values from packed struct BEFORE find_if to avoid alignment issues
                    uint32_t search_origin, search_seq;
                    std::memcpy(&search_origin, &interest.origin, sizeof(uint32_t));
                    std::memcpy(&search_seq, &interest.seq_num, sizeof(uint32_t));

                    // Duplicata: mesmo origin + mesmo seq_num
                    auto it = std::find_if(interests.begin(), interests.end(),
                                           [search_origin, search_seq](const Interest &i) {
                                               return (i.requester == search_origin) &&
                                                      (i.seq_num == search_seq);
                                           });

                    if (it == interests.end()) {
                        // Novo interest: guarda seq + origin + MAC
                        // Usa memcpy para evitar problemas de alinhamento em packed structs
                        uint32_t seq, org, per;
                        uint64_t ti, tf;
                        std::memcpy(&seq, &interest.seq_num, sizeof(uint32_t));
                        std::memcpy(&org, &interest.origin, sizeof(uint32_t));
                        std::memcpy(&per, &interest.period, sizeof(uint32_t));
                        std::memcpy(&ti, &interest.TI, sizeof(uint64_t));
                        std::memcpy(&tf, &interest.TF, sizeof(uint64_t));

                        interests.emplace_back(seq, org, interest.requester_mac, per, ti, tf);

                        uint16_t int_type;
                        std::memcpy(&int_type, &interest.type, sizeof(uint16_t));

                        Debug::log("[", org, "→", _origin, "] INTEREST seq=", seq,
                                  " type=0x", std::hex, int_type, std::dec,
                                  " period=", per, "us - ACCEPTED (total=", interests.size(), ")");
                    } else {
                        // Atualiza interest existente
                        uint32_t seq, org, per;
                        uint64_t ti, tf;
                        std::memcpy(&seq, &interest.seq_num, sizeof(uint32_t));
                        std::memcpy(&org, &interest.origin, sizeof(uint32_t));
                        std::memcpy(&per, &interest.period, sizeof(uint32_t));
                        std::memcpy(&ti, &interest.TI, sizeof(uint64_t));
                        std::memcpy(&tf, &interest.TF, sizeof(uint64_t));

                        *it = Interest(seq, org, interest.requester_mac, per, ti, tf);

                        uint16_t int_type;
                        std::memcpy(&int_type, &interest.type, sizeof(uint16_t));

                        Debug::log("[", org, "→", _origin, "] INTEREST seq=", seq,
                                  " type=0x", std::hex, int_type, std::dec,
                                  " - DUPLICATE (updated)");
                    }

                    recalculate_gcd();
                } else {
                    // Usa memcpy para evitar problemas de alinhamento
                    uint32_t seq, org;
                    uint16_t int_type;
                    std::memcpy(&seq, &interest.seq_num, sizeof(uint32_t));
                    std::memcpy(&org, &interest.origin, sizeof(uint32_t));
                    std::memcpy(&int_type, &interest.type, sizeof(uint16_t));

                    Debug::log("[", org, "→", _origin, "] INTEREST seq=", seq,
                              " type=0x", std::hex, int_type, std::dec,
                              " - REJECTED (not producer)");
                }
            } else if (msg.msg_type == MSG_RESPONSE) {
                // Armazenar response SERIALIZADA (não deserializar aqui para evitar cópia de packed struct!)
                SerializedResponse ser_resp;
                ser_resp.size = msg.size;
                std::memcpy(ser_resp.buffer, msg.payload, msg.size);

                // Adicionar à fila (SAFE: SerializedResponse não é packed)
                {
                    std::lock_guard<std::mutex> lock(_response_queue_mutex);
                    _response_queue.push(ser_resp);
                }

                // Notificar receive_response()
                _response_cv.notify_one();

                // Removido log "QUEUED" para reduzir ruído; logs detalhados
                // agora são emitidos nas pontas (Communicator/Protocol/NIC/SHM).
            } else if (msg.msg_type == MSG_JOIN) {
                // P6: JOIN message - forward to Protocol
                JoinMessage join;
                join.deserialize(msg.payload);
                _channel->handle_join(join, from);
            } else if (msg.msg_type == MSG_KEY_DISTRIBUTION) {
                // P6: KEY_DISTRIBUTION message - forward to Protocol
                KeyDistributionMessage key_dist;
                key_dist.deserialize(msg.payload);
                _channel->handle_key_distribution(key_dist);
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
        std::vector<uint32_t> periods;

        // Coletar todos os períodos
        for (const auto &[type, interests]: _interests) {
            for (const auto &interest: interests) {
                periods.push_back(interest.period);
            }
        }

        if (periods.empty()) {
            _gcd_period = 1000; // 1ms padrão
        } else {
            _gcd_period = calculate_gcd(periods);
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

    /**
     * Obtém timestamp atual em microsegundos desde epoch
     */
    uint64_t get_timestamp_us() const {
        auto now = std::chrono::system_clock::now();
        auto duration = now.time_since_epoch();
        return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
    }

private:
    Channel *_channel;
    Address _address;
    uint32_t _origin;

    // Contadores de sequence numbers
    std::atomic<uint32_t> _next_interest_seq;
    std::atomic<uint32_t> _next_response_seq;

    // Produtores: type -> callback
    std::map<uint16_t, ProducerCallback> _producers;
    std::mutex _producers_mutex;

    // Interesses recebidos: type -> lista de interessados
    std::map<uint16_t, std::vector<Interest> > _interests;
    std::mutex _interests_mutex;

    // Estrutura para armazenar response serializada (evita cópia de packed struct)
    struct SerializedResponse {
        uint8_t buffer[ResponseMessage::MAX_VALUE_SIZE + 100];
        uint16_t size;

        SerializedResponse() : size(0) {
            std::memset(buffer, 0, sizeof(buffer));
        }
    };

    // Fila de responses SERIALIZADAS para receive_response()
    std::queue<SerializedResponse> _response_queue;
    std::mutex _response_queue_mutex;
    std::condition_variable _response_cv;

    // Threads
    std::thread _listener_thread;
    std::thread _responder_thread;
    std::atomic<bool> _running;
    std::atomic<uint32_t> _gcd_period; // Período atual em us
};

#endif // COMPONENT_H
