#ifndef IPC_H
#define IPC_H

#include <cstdint>
#include <cstring>
#include <cerrno>
#include <iostream>
#include <atomic>
#include <chrono>
#include <stdexcept>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include "debug.h"

/**
 * IPC - Inter-Process Communication entre Component Process e Gateway Process
 *
 * Arquitetura:
 * ============
 *
 *   Component Process                   Gateway Process
 *   ┌─────────────┐                    ┌─────────────┐
 *   │ Component   │                    │  Protocol   │
 *   │     ↓       │                    │     ↕       │
 *   │Communicator │                    │    IPC      │
 *   │     ↓       │                    └──────┬──────┘
 *   │    IPC      │◄── Shared Memory ────────►│
 *   └─────────────┘
 *
 * Shared Memory Layout:
 * =====================
 *
 *   ┌─────────────────────────────────────────────────────────────┐
 *   │  Ring Buffer: Gateway → Components (BROADCAST)              │
 *   │  - Gateway escreve, todos Components leem                   │
 *   │  - Cada Component tem seu próprio read_idx                  │
 *   │  - Mensagem fica disponível até TODOS lerem                 │
 *   ├─────────────────────────────────────────────────────────────┤
 *   │  Ring Buffer: Components → Gateway (MULTIPLEX)              │
 *   │  - Qualquer Component pode escrever (com mutex)             │
 *   │  - Gateway é o único leitor                                 │
 *   ├─────────────────────────────────────────────────────────────┤
 *   │  Metadata                                                   │
 *   │  - component_count: quantos Components estão conectados     │
 *   │  - component_ids[]: IDs dos Components conectados           │
 *   └─────────────────────────────────────────────────────────────┘
 *
 * Notificação (eventfd):
 * ======================
 *   - eventfd_to_components: Gateway sinaliza quando escreve
 *   - eventfd_to_gateway: Components sinalizam quando escrevem
 *   - Threads usam epoll para esperar sem polling
 *
 * Roteamento:
 * ===========
 *   - Port identifica o Component (não precisa de MAC no IPC)
 *   - Port 0xFFFF = broadcast (todos recebem)
 *   - Communicator filtra por data_type após receber
 */

class IPC {
public:
    // =========================================================================
    // Constantes
    // =========================================================================
    static constexpr unsigned int MTU = 1500;
    static constexpr unsigned int RING_SIZE = 64;
    static constexpr unsigned int MAX_COMPONENTS = 8;
    static constexpr const char* SHM_NAME = "/automotive_ipc";

    // =========================================================================
    // Estruturas
    // =========================================================================

    /**
     * Address - Endereço de um Component
     * Port é o identificador principal (MAC opcional, pode ser zerado)
     */
    struct Address {
        uint8_t mac[6];
        uint16_t port;

        Address() : port(0) {
            std::memset(mac, 0, 6);
        }

        Address(const uint8_t* m, uint16_t p) : port(p) {
            if (m) std::memcpy(mac, m, 6);
            else std::memset(mac, 0, 6);
        }
    };

    /**
     * Slot do Ring Buffer
     * Contém uma mensagem completa
     */
    struct RingSlot {
        std::atomic<uint32_t> sequence;  // Número de sequência (para detectar mensagem nova)
        uint16_t src_port;               // Porta de origem
        uint16_t dst_port;               // Porta destino (0xFFFF = broadcast)
        uint16_t size;                   // Tamanho do payload
        uint8_t msg_type;                // Tipo de mensagem (MsgType do Protocol)
        uint8_t _pad;                    // Padding para alinhamento
        uint8_t data[MTU];               // Payload
    };

    /**
     * Ring Buffer Header
     */
    struct RingHeader {
        std::atomic<uint32_t> write_seq;                  // Sequência de escrita
        std::atomic<uint32_t> read_seq[MAX_COMPONENTS];   // Sequência de leitura por Component
        std::atomic<uint32_t> write_lock;                 // Spinlock para múltiplos writers
    };

    /**
     * Região de Shared Memory
     */
    struct SharedRegion {
        // Metadata
        std::atomic<uint32_t> component_count;
        uint16_t component_ports[MAX_COMPONENTS];

        // Ring: Gateway → Components (1 writer, N readers)
        RingHeader gw_to_comp_header;
        RingSlot gw_to_comp_slots[RING_SIZE];

        // Ring: Components → Gateway (N writers, 1 reader)
        RingHeader comp_to_gw_header;
        RingSlot comp_to_gw_slots[RING_SIZE];

        // eventfd file descriptors (compartilhados via fork ou passados via socket)
        int eventfd_to_components;
        int eventfd_to_gateway;
    };

    // =========================================================================
    // Lifecycle - Inicialização e Conexão
    // =========================================================================

    /**
     * initialize() - Chamado pelo Gateway Process
     */
    static void initialize() {
        if (_region != nullptr) {
            Debug::log("[IPC] Already initialized");
            return;
        }

        Debug::log("[IPC] Gateway initializing...");

        // 1. Criar shared memory
        _shm_fd = shm_open(SHM_NAME, O_CREAT | O_RDWR, 0666);
        if (_shm_fd == -1) {
            throw std::runtime_error("IPC::initialize() - shm_open failed");
        }

        // 2. Definir tamanho
        if (ftruncate(_shm_fd, sizeof(SharedRegion)) == -1) {
            close(_shm_fd);
            shm_unlink(SHM_NAME);
            throw std::runtime_error("IPC::initialize() - ftruncate failed");
        }

        // 3. Mapear memória
        _region = static_cast<SharedRegion*>(
            mmap(nullptr, sizeof(SharedRegion), PROT_READ | PROT_WRITE, MAP_SHARED, _shm_fd, 0)
        );
        if (_region == MAP_FAILED) {
            close(_shm_fd);
            shm_unlink(SHM_NAME);
            throw std::runtime_error("IPC::initialize() - mmap failed");
        }

        // 4. Inicializar estruturas
        _region->component_count.store(0);
        std::memset(_region->component_ports, 0, sizeof(_region->component_ports));

        // Gateway → Components ring
        _region->gw_to_comp_header.write_seq.store(0);
        _region->gw_to_comp_header.write_lock.store(0);
        for (unsigned int i = 0; i < MAX_COMPONENTS; ++i) {
            _region->gw_to_comp_header.read_seq[i].store(0);
        }
        for (unsigned int i = 0; i < RING_SIZE; ++i) {
            _region->gw_to_comp_slots[i].sequence.store(0);
        }

        // Components → Gateway ring
        _region->comp_to_gw_header.write_seq.store(0);
        _region->comp_to_gw_header.write_lock.store(0);
        _region->comp_to_gw_header.read_seq[0].store(0);  // Gateway usa índice 0
        for (unsigned int i = 0; i < RING_SIZE; ++i) {
            _region->comp_to_gw_slots[i].sequence.store(0);
        }

        // 5. Criar eventfds
        _eventfd_to_components = eventfd(0, EFD_NONBLOCK);
        _eventfd_to_gateway = eventfd(0, EFD_NONBLOCK);
        if (_eventfd_to_components == -1 || _eventfd_to_gateway == -1) {
            cleanup();
            throw std::runtime_error("IPC::initialize() - eventfd failed");
        }

        // Salvar nos shared region para Components acessarem
        _region->eventfd_to_components = _eventfd_to_components;
        _region->eventfd_to_gateway = _eventfd_to_gateway;

        _is_gateway = true;
        Debug::log("[IPC] Gateway initialized, shm_fd=", _shm_fd);
    }

    /**
     * attach() - Chamado pelo Component Process
     *
     * IMPORTANTE: Após fork(), o processo filho herda os membros estáticos do pai.
     * Se o pai era Gateway (_is_gateway=true), o filho precisa fazer attach como Component.
     * Verificamos isso e resetamos os membros para permitir o attach correto.
     */
    static int attach(uint16_t component_port) {
        std::cout << "[IPC::attach] START port=" << component_port
                  << " _region=" << (_region != nullptr ? "set" : "null")
                  << " _is_gateway=" << _is_gateway << std::endl;
        std::cout.flush();

        // Se já é um Component com attach válido, retorna
        if (_region != nullptr && !_is_gateway && _my_component_idx >= 0) {
            Debug::log("[IPC] Already attached as Component idx=", _my_component_idx);
            return _my_component_idx;
        }

        // Após fork() de Gateway: filho herda _region mas precisa fazer attach próprio
        // Resetamos para permitir attach correto como Component
        // NOTE: Don't use Debug::log here - after fork(), parent's mutex may be locked!
        if (_region != nullptr && _is_gateway) {
            std::cout << "[IPC::attach] Post-fork: resetting Gateway state" << std::endl;
            std::cout.flush();
            // Não fechamos _shm_fd pois o descritor é compartilhado com pai
            // Apenas resetamos estado local
            _region = nullptr;
            _shm_fd = -1;
            _is_gateway = false;
            _my_component_idx = -1;
            _my_port = 0;
            _shutdown_requested = false;  // Reset for new Component
            // eventfds são herdados do pai e continuam válidos
        }

        std::cout << "[IPC::attach] Opening shm " << SHM_NAME << std::endl;
        std::cout.flush();

        // 1. Abrir shared memory existente
        std::cout << "[IPC::attach] Calling shm_open..." << std::endl;
        std::cout.flush();
        _shm_fd = shm_open(SHM_NAME, O_RDWR, 0666);
        std::cout << "[IPC::attach] shm_open returned " << _shm_fd << " errno=" << errno << std::endl;
        std::cout.flush();
        if (_shm_fd == -1) {
            std::cerr << "[IPC::attach] shm_open FAILED errno=" << errno << " (" << strerror(errno) << ")" << std::endl;
            throw std::runtime_error("IPC::attach() - shm_open failed (Gateway not initialized?)");
        }

        // 2. Mapear memória
        _region = static_cast<SharedRegion*>(
            mmap(nullptr, sizeof(SharedRegion), PROT_READ | PROT_WRITE, MAP_SHARED, _shm_fd, 0)
        );
        if (_region == MAP_FAILED) {
            close(_shm_fd);
            throw std::runtime_error("IPC::attach() - mmap failed");
        }

        // 3. Registrar este Component
        uint32_t idx = _region->component_count.fetch_add(1);
        if (idx >= MAX_COMPONENTS) {
            _region->component_count.fetch_sub(1);
            munmap(_region, sizeof(SharedRegion));
            close(_shm_fd);
            throw std::runtime_error("IPC::attach() - too many components");
        }

        _region->component_ports[idx] = component_port;
        _my_component_idx = static_cast<int>(idx);
        _my_port = component_port;

        // 4. Inicializar read_seq para este Component
        uint32_t current_write = _region->gw_to_comp_header.write_seq.load();
        _region->gw_to_comp_header.read_seq[idx].store(current_write);

        // 5. Obter eventfds
        _eventfd_to_components = _region->eventfd_to_components;
        _eventfd_to_gateway = _region->eventfd_to_gateway;

        _is_gateway = false;
        // NOTE: Don't use Debug::log here - mutex may be deadlocked after fork()
        std::cout << "[IPC] Component attached, idx=" << _my_component_idx << " port=" << _my_port << std::endl;
        std::cout.flush();

        return _my_component_idx;
    }

    /**
     * detach() - Component se desconecta
     */
    static void detach() {
        if (_region == nullptr) return;

        Debug::log("[IPC] Component detaching, idx=", _my_component_idx);

        // Nota: não decrementamos component_count para evitar race conditions
        // O slot fica "órfão" mas não causa problemas

        munmap(_region, sizeof(SharedRegion));
        close(_shm_fd);

        _region = nullptr;
        _shm_fd = -1;
        _my_component_idx = -1;
        _my_port = 0;
    }

    /**
     * cleanup() - Chamado pelo Gateway no shutdown
     */
    static void cleanup() {
        if (_region == nullptr) return;

        Debug::log("[IPC] Gateway cleaning up...");

        if (_eventfd_to_components != -1) close(_eventfd_to_components);
        if (_eventfd_to_gateway != -1) close(_eventfd_to_gateway);

        munmap(_region, sizeof(SharedRegion));
        close(_shm_fd);
        shm_unlink(SHM_NAME);

        _region = nullptr;
        _shm_fd = -1;
        _eventfd_to_components = -1;
        _eventfd_to_gateway = -1;

        Debug::log("[IPC] Gateway cleanup complete");
    }

    // =========================================================================
    // API para Communicator (Component side)
    // =========================================================================

    /**
     * send_impl() - Envia mensagem do Component para Gateway
     */
    int send_impl(const Address& from, const Address& to,
                  const void* data, unsigned int size) {
        if (_region == nullptr || size > MTU) {
            return -1;
        }

        RingHeader& header = _region->comp_to_gw_header;
        RingSlot* slots = _region->comp_to_gw_slots;

        // 1. Adquirir spinlock (para múltiplos Components escrevendo)
        while (header.write_lock.exchange(1) == 1) {
            // Spin - em produção poderia usar pause/yield
        }

        // 2. Obter próximo slot
        uint32_t seq = header.write_seq.load();
        uint32_t idx = seq % RING_SIZE;
        RingSlot& slot = slots[idx];

        // 3. Escrever dados
        slot.src_port = from.port;
        slot.dst_port = to.port;
        slot.size = static_cast<uint16_t>(size);
        std::memcpy(slot.data, data, size);

        // 4. Publicar (memory barrier implícito no store)
        slot.sequence.store(seq + 1, std::memory_order_release);
        header.write_seq.store(seq + 1, std::memory_order_release);

        // 5. Liberar spinlock
        header.write_lock.store(0);

        // 6. Sinalizar Gateway
        signal_event(_eventfd_to_gateway);

        Debug::log("[IPC] Component sent ", size, " bytes to Gateway");
        return static_cast<int>(size);
    }

    /**
     * receive_impl() - Recebe mensagem do Gateway (blocking)
     * Returns: message size on success, -1 if shutdown or error
     */
    int receive_impl(Address* from, void* data,
                     unsigned int max_size, uint16_t local_port) {
        if (_region == nullptr || _my_component_idx < 0) {
            return -1;
        }

        RingHeader& header = _region->gw_to_comp_header;
        RingSlot* slots = _region->gw_to_comp_slots;
        int idx = _my_component_idx;

        while (!_shutdown_requested) {
            // 1. Verificar se há mensagem nova
            uint32_t my_seq = header.read_seq[idx].load(std::memory_order_acquire);
            uint32_t write_seq = header.write_seq.load(std::memory_order_acquire);

            if (my_seq < write_seq) {
                // Há mensagem(ns) disponível(is)
                uint32_t slot_idx = my_seq % RING_SIZE;
                RingSlot& slot = slots[slot_idx];

                // Verificar se o slot tem a sequência esperada
                uint32_t slot_seq = slot.sequence.load(std::memory_order_acquire);
                if (slot_seq == my_seq + 1) {
                    // Ler dados
                    uint16_t msg_size = slot.size;
                    if (msg_size > max_size) msg_size = static_cast<uint16_t>(max_size);

                    from->port = slot.src_port;
                    std::memcpy(data, slot.data, msg_size);

                    // Avançar read_seq
                    header.read_seq[idx].store(my_seq + 1, std::memory_order_release);

                    Debug::log("[IPC] Component received ", msg_size, " bytes from Gateway");
                    return msg_size;
                }
            }

            // 2. Esperar notificação (will be woken up by signal_event or shutdown)
            wait_for_event(_eventfd_to_components);
        }

        // Shutdown requested
        return -1;
    }

    /**
     * request_shutdown() - Signal that Component is shutting down
     * This wakes up any blocked receive_impl() calls
     */
    void request_shutdown() {
        _shutdown_requested = true;
        // Wake up the receiver thread blocked in wait_for_event
        if (_eventfd_to_components != -1) {
            signal_event(_eventfd_to_components);
        }
    }

    // =========================================================================
    // API para Protocol (Gateway side)
    // =========================================================================

    /**
     * gateway_send() - Envia mensagem do Gateway para Components (broadcast)
     */
    static int gateway_send(uint16_t src_port, uint16_t dst_port,
                            const void* data, unsigned int size, uint8_t msg_type = 0) {
        if (_region == nullptr || size > MTU) {
            return -1;
        }

        RingHeader& header = _region->gw_to_comp_header;
        RingSlot* slots = _region->gw_to_comp_slots;

        // Gateway é único writer, não precisa de lock

        // 1. Obter próximo slot
        uint32_t seq = header.write_seq.load();
        uint32_t idx = seq % RING_SIZE;
        RingSlot& slot = slots[idx];

        // 2. Escrever dados
        slot.src_port = src_port;
        slot.dst_port = dst_port;
        slot.size = static_cast<uint16_t>(size);
        slot.msg_type = msg_type;
        std::memcpy(slot.data, data, size);

        // 3. Publicar
        slot.sequence.store(seq + 1, std::memory_order_release);
        header.write_seq.store(seq + 1, std::memory_order_release);

        // 4. Sinalizar todos os Components
        signal_event(_eventfd_to_components);

        Debug::log("[IPC] Gateway sent ", size, " bytes to Components, msg_type=", static_cast<int>(msg_type));
        return static_cast<int>(size);
    }

    /**
     * gateway_receive() - Recebe mensagem de Component (blocking)
     */
    static int gateway_receive(uint16_t* src_port, uint16_t* dst_port,
                               void* data, unsigned int max_size) {
        if (_region == nullptr) {
            return -1;
        }

        RingHeader& header = _region->comp_to_gw_header;
        RingSlot* slots = _region->comp_to_gw_slots;

        while (true) {
            // 1. Verificar se há mensagem nova
            uint32_t my_seq = header.read_seq[0].load(std::memory_order_acquire);
            uint32_t write_seq = header.write_seq.load(std::memory_order_acquire);

            if (my_seq < write_seq) {
                uint32_t slot_idx = my_seq % RING_SIZE;
                RingSlot& slot = slots[slot_idx];

                uint32_t slot_seq = slot.sequence.load(std::memory_order_acquire);
                if (slot_seq == my_seq + 1) {
                    // Ler dados
                    uint16_t msg_size = slot.size;
                    if (msg_size > max_size) msg_size = static_cast<uint16_t>(max_size);

                    *src_port = slot.src_port;
                    *dst_port = slot.dst_port;
                    std::memcpy(data, slot.data, msg_size);

                    // Avançar read_seq
                    header.read_seq[0].store(my_seq + 1, std::memory_order_release);

                    Debug::log("[IPC] Gateway received ", msg_size, " bytes from Component");
                    return msg_size;
                }
            }

            // 2. Esperar notificação
            wait_for_event(_eventfd_to_gateway);
        }
    }

    // =========================================================================
    // Utilities
    // =========================================================================

    /**
     * get_sync_timestamp_us() - Retorna timestamp sincronizado
     */
    uint64_t get_sync_timestamp_us() const {
        auto now = std::chrono::steady_clock::now();
        auto duration = now.time_since_epoch();
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(duration).count()
        );
    }

    /**
     * is_initialized() - Verifica se IPC está pronto
     */
    static bool is_initialized() {
        return _region != nullptr;
    }

private:
    // =========================================================================
    // Membros Estáticos
    // =========================================================================
    static SharedRegion* _region;
    static int _shm_fd;
    static int _eventfd_to_components;
    static int _eventfd_to_gateway;
    static bool _is_gateway;
    static int _my_component_idx;
    static uint16_t _my_port;
    static bool _shutdown_requested;

    // =========================================================================
    // Helpers Internos
    // =========================================================================

    /**
     * wait_for_event() - Espera notificação em eventfd (blocking)
     */
    static void wait_for_event(int efd) {
        uint64_t val;
        // Loop para lidar com EAGAIN (nonblocking) e sinais
        while (true) {
            ssize_t ret = read(efd, &val, sizeof(val));
            if (ret == sizeof(val)) {
                return;  // Evento recebido
            }
            if (ret == -1 && errno == EAGAIN) {
                // Sem eventos, fazer um pequeno sleep e tentar novamente
                // Em produção usaríamos epoll_wait
                usleep(100);  // 100us
                continue;
            }
            // Outro erro ou EOF
            return;
        }
    }

    /**
     * signal_event() - Sinaliza eventfd
     */
    static void signal_event(int efd) {
        uint64_t val = 1;
        write(efd, &val, sizeof(val));
    }
};

// =========================================================================
// Inicialização de membros estáticos
// =========================================================================
inline IPC::SharedRegion* IPC::_region = nullptr;
inline int IPC::_shm_fd = -1;
inline int IPC::_eventfd_to_components = -1;
inline int IPC::_eventfd_to_gateway = -1;
inline bool IPC::_is_gateway = false;
inline int IPC::_my_component_idx = -1;
inline uint16_t IPC::_my_port = 0;
inline bool IPC::_shutdown_requested = false;

#endif // IPC_H