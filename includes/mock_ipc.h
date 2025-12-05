#ifndef MOCK_IPC_H
#define MOCK_IPC_H

#include <cstdint>
#include <cstring>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <atomic>
#include <array>
#include "debug.h"

/**
 * MockIPC - Mock para IPC entre Communicator e Protocol/Gateway
 *
 * Interface que será implementada pela IPC real (ComponentIPCChannel).
 * Por enquanto simula um canal de comunicação usando fila em memória.
 *
 * Contrato da interface IPC:
 * - Address: struct com mac[6] (identifica VM) + port (identifica Component)
 * - MTU: tamanho máximo de mensagem
 * - send_impl(from, to, data, size): envia dados
 * - receive_impl(from, data, max_size, local_port): recebe dados (bloqueia)
 * - get_sync_timestamp_us(): retorna timestamp sincronizado
 */
class MockIPC {
public:
    // =========================================================
    // Constantes
    // =========================================================
    static constexpr unsigned int MTU = 1500;

    // =========================================================
    // Estrutura de Endereço: {MAC, Port}
    // - MAC: identifica a VM/veículo (6 bytes)
    // - Port: identifica o Component dentro da VM (origin)
    // =========================================================
    struct Address {
        uint8_t mac[6];     // MAC address da VM
        uint16_t port;      // Port = origin do Component

        Address() : port(0) {
            std::memset(mac, 0, 6);
        }

        Address(const uint8_t* m, uint16_t p) : port(p) {
            if (m != nullptr) {
                std::memcpy(mac, m, 6);
            } else {
                std::memset(mac, 0, 6);
            }
        }

        // Construtor com array
        Address(const std::array<uint8_t, 6>& m, uint16_t p) : port(p) {
            std::memcpy(mac, m.data(), 6);
        }

        bool operator==(const Address& other) const {
            return std::memcmp(mac, other.mac, 6) == 0 && port == other.port;
        }

        bool is_broadcast_mac() const {
            return mac[0] == 0xFF && mac[1] == 0xFF && mac[2] == 0xFF &&
                   mac[3] == 0xFF && mac[4] == 0xFF && mac[5] == 0xFF;
        }

        bool is_broadcast_port() const {
            return port == 0xFF || port == 0xFFFF;
        }
    };

    // =========================================================
    // Construtor / Destrutor
    // =========================================================
    MockIPC() : _running(true) {
        Debug::log("[MockIPC] Created");
    }

    ~MockIPC() {
        shutdown();
        Debug::log("[MockIPC] Destroyed");
    }

    // =========================================================
    // Interface Principal (contrato para IPC real)
    // =========================================================

    /**
     * Envia dados para um destinatário
     * @param from: Endereço de origem {MAC, Port}
     * @param to: Endereço de destino {MAC, Port}
     * @param data: Ponteiro para dados
     * @param size: Tamanho dos dados
     * @return: Bytes enviados ou -1 em erro
     */
    int send_impl(const Address& from, const Address& to,
                  const void* data, unsigned int size) {
        if (!_running) {
            return -1;
        }

        if (size > MTU) {
            Debug::log("[MockIPC] ERROR: size ", size, " > MTU ", MTU);
            return -1;
        }

        if (data == nullptr || size == 0) {
            Debug::log("[MockIPC] ERROR: invalid data or size");
            return -1;
        }

        // Cria pacote e coloca na fila
        {
            std::lock_guard<std::mutex> lock(_mutex);

            Packet pkt;
            pkt.from = from;
            pkt.to = to;
            pkt.size = size;
            std::memcpy(pkt.data, data, size);

            _queue.push(pkt);
        }

        // Notifica quem está esperando
        _cv.notify_all();

        Debug::log("[MockIPC] send_impl: ", size, " bytes ",
                   "from port=", from.port, " to port=", to.port);

        return static_cast<int>(size);
    }

    /**
     * Recebe dados (bloqueia até ter dados disponíveis)
     * @param from: Endereço de origem (saída)
     * @param data: Buffer para dados
     * @param max_size: Tamanho máximo do buffer
     * @param local_port: Porta local para filtrar mensagens
     * @return: Bytes recebidos ou -1 em erro/shutdown
     */
    int receive_impl(Address* from, void* data,
                     unsigned int max_size, uint16_t local_port) {
        std::unique_lock<std::mutex> lock(_mutex);

        // Espera até ter pacote na fila ou shutdown
        _cv.wait(lock, [this] {
            return !_queue.empty() || !_running;
        });

        // Se shutdown, retorna -1
        if (!_running && _queue.empty()) {
            return -1;
        }

        // Pega pacote da fila
        Packet pkt = _queue.front();
        _queue.pop();

        // Preenche endereço de origem
        if (from != nullptr) {
            *from = pkt.from;
        }

        // Copia dados
        unsigned int copy_size = (pkt.size < max_size) ? pkt.size : max_size;
        std::memcpy(data, pkt.data, copy_size);

        Debug::log("[MockIPC] receive_impl: ", copy_size, " bytes ",
                   "from port=", pkt.from.port, " for port=", local_port);

        return static_cast<int>(copy_size);
    }

    /**
     * Retorna timestamp sincronizado em microsegundos
     * Na implementação real, usará PTP. Aqui usa clock do sistema.
     */
    uint64_t get_sync_timestamp_us() const {
        auto now = std::chrono::steady_clock::now();
        auto duration = now.time_since_epoch();
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(duration).count()
        );
    }

    // =========================================================
    // Controle de Ciclo de Vida
    // =========================================================

    void shutdown() {
        _running = false;
        _cv.notify_all();
        Debug::log("[MockIPC] Shutdown");
    }

    bool is_running() const {
        return _running;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(_mutex);
        while (!_queue.empty()) {
            _queue.pop();
        }
    }

    size_t queue_size() const {
        std::lock_guard<std::mutex> lock(_mutex);
        return _queue.size();
    }

private:
    // =========================================================
    // Estrutura Interna
    // =========================================================
    struct Packet {
        Address from;
        Address to;
        unsigned int size;
        uint8_t data[MTU];

        Packet() : size(0) {
            std::memset(data, 0, MTU);
        }
    };

    // =========================================================
    // Membros
    // =========================================================
    std::queue<Packet> _queue;
    mutable std::mutex _mutex;
    std::condition_variable _cv;
    std::atomic<bool> _running;
};

#endif // MOCK_IPC_H