#pragma once

#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/sem.h>
#include <cstring>
#include <cstdint>
#include <stdexcept>
#include <unistd.h>

/**
 * ComponentIPCChannel - IPC real entre processos componentes e gateway
 *
 * Usa System V IPC (shmget/semget) com ring buffer ÚNICO compartilhado.
 * SEM POLLING - usa semáforos para sincronização.
 *
 * Gateway chama initialize() primeiro, componentes chamam attach() depois.
 * Protocol lê ring e faz notify(dst_port, msg) para acordar observers específicos.
 */
class ComponentIPCChannel
{
public:
    static constexpr size_t MTU = 1500;
    static constexpr size_t RING_SIZE = 64;  // Maior para múltiplos componentes

    // -------------------------------------------------------------------------
    // Estruturas do Ring Buffer
    // -------------------------------------------------------------------------

    struct RingHeader {
        uint32_t head;  // Índice do produtor
        uint32_t tail;  // Índice do consumidor
    } __attribute__((packed));

    struct RingSlot {
        uint32_t busy;              // 0=livre, 1=ocupado
        uint16_t src_port;          // Porta de origem
        uint16_t dst_port;          // Porta de destino (0xFF = broadcast)
        uint16_t payload_size;      // Tamanho dos dados
        uint8_t payload[MTU];       // Dados da mensagem
    } __attribute__((packed));

    struct RingRegion {
        RingHeader header;
        RingSlot slots[RING_SIZE];
    } __attribute__((packed));

    // -------------------------------------------------------------------------
    // Métodos Públicos
    // -------------------------------------------------------------------------

    /**
     * initialize - Cria memória compartilhada ÚNICA (chamado por Gateway)
     *
     * Cria ring buffer compartilhado e semáforos para sincronização.
     * Deve ser chamado PRIMEIRO pelo processo Gateway antes dos componentes.
     */
    static void initialize()
    {
        if (_initialized) {
            return;  // Já inicializado
        }

        // 1. Gera chave IPC a partir de arquivo conhecido
        key_t key = ftok("/tmp/automotive_ipc", 'G');  // 'G' = Gateway
        if (key == -1) {
            throw std::runtime_error("ComponentIPCChannel::initialize() - ftok failed");
        }

        // 2. Cria memória compartilhada
        _shmid = shmget(key, sizeof(RingRegion), IPC_CREAT | 0666);
        if (_shmid == -1) {
            throw std::runtime_error("ComponentIPCChannel::initialize() - shmget failed");
        }

        // 3. Anexa memória compartilhada
        _region = static_cast<RingRegion*>(shmat(_shmid, NULL, 0));
        if (_region == (void*)-1) {
            throw std::runtime_error("ComponentIPCChannel::initialize() - shmat failed");
        }

        // 4. Inicializa header do ring
        _region->header.head = 0;
        _region->header.tail = 0;

        // 5. Limpa todos os slots
        for (size_t i = 0; i < RING_SIZE; ++i) {
            _region->slots[i].busy = 0;
            _region->slots[i].src_port = 0;
            _region->slots[i].dst_port = 0;
            _region->slots[i].payload_size = 0;
        }

        // 6. Cria conjunto de semáforos
        // [0] = mutex (para proteção do ring)
        // [1] = items_available (contador de itens no ring)
        // [2] = slots_available (contador de slots livres)
        _semid = semget(key + 0x10000, 3, IPC_CREAT | 0666);
        if (_semid == -1) {
            shmdt(_region);
            throw std::runtime_error("ComponentIPCChannel::initialize() - semget failed");
        }

        // 7. Inicializa semáforos
        semctl(_semid, 0, SETVAL, 1);           // mutex = 1 (desbloqueado)
        semctl(_semid, 1, SETVAL, 0);           // items_available = 0 (vazio)
        semctl(_semid, 2, SETVAL, RING_SIZE);   // slots_available = RING_SIZE (cheio)

        _initialized = true;
    }

    /**
     * attach - Componente se anexa ao ring existente (chamado por Communicator)
     *
     * Deve ser chamado DEPOIS que o Gateway já executou initialize().
     */
    static void attach()
    {
        if (_initialized) {
            return;  // Já anexado
        }

        // 1. Gera chave IPC (mesma do Gateway)
        key_t key = ftok("/tmp/automotive_ipc", 'G');
        if (key == -1) {
            throw std::runtime_error("ComponentIPCChannel::attach() - ftok failed");
        }

        // 2. Abre memória compartilhada existente (NÃO cria)
        _shmid = shmget(key, sizeof(RingRegion), 0666);
        if (_shmid == -1) {
            throw std::runtime_error("ComponentIPCChannel::attach() - shmget failed (Gateway not initialized?)");
        }

        // 3. Anexa memória compartilhada
        _region = static_cast<RingRegion*>(shmat(_shmid, NULL, 0));
        if (_region == (void*)-1) {
            throw std::runtime_error("ComponentIPCChannel::attach() - shmat failed");
        }

        // 4. Abre conjunto de semáforos existente
        _semid = semget(key + 0x10000, 3, 0666);
        if (_semid == -1) {
            shmdt(_region);
            throw std::runtime_error("ComponentIPCChannel::attach() - semget failed");
        }

        _initialized = true;
    }

    /**
     * write - Escreve mensagem no ring (usado por Communicator e Protocol)
     *
     * @param src_port Porta de origem
     * @param dst_port Porta de destino (0xFF = broadcast)
     * @param data Ponteiro para dados
     * @param size Tamanho dos dados (máx MTU)
     * @return Bytes escritos ou -1 em erro
     *
     * BLOQUEIA se não houver slots disponíveis.
     */
    static int write(uint16_t src_port, uint16_t dst_port, const void* data, uint16_t size)
    {
        if (!_initialized) {
            return -1;
        }

        if (size > MTU) {
            return -1;  // Payload muito grande
        }

        // 1. Espera slot disponível (BLOQUEIA se ring cheio)
        sem_wait(_semid, 2);

        // 2. Lock mutex
        sem_wait(_semid, 0);

        // 3. Pega posição atual do head
        uint32_t head = _region->header.head;
        RingSlot& slot = _region->slots[head];

        // 4. Preenche slot
        slot.src_port = src_port;
        slot.dst_port = dst_port;
        slot.payload_size = size;
        std::memcpy(slot.payload, data, size);
        slot.busy = 1;

        // 5. Avança head (circular)
        _region->header.head = (head + 1) % RING_SIZE;

        // 6. Unlock mutex
        sem_post(_semid, 0);

        // 7. Sinaliza item disponível (ACORDA LEITORES!)
        sem_post(_semid, 1);

        return size;
    }

    /**
     * read - Lê mensagem do ring (usado por Protocol)
     *
     * @param src_port Ponteiro para receber porta de origem
     * @param dst_port Ponteiro para receber porta de destino
     * @param data Buffer para receber dados
     * @param max_size Tamanho máximo do buffer
     * @return Bytes lidos
     *
     * BLOQUEIA até haver mensagem disponível (SEM POLLING!).
     */
    static int read(uint16_t* src_port, uint16_t* dst_port, void* data, uint16_t max_size)
    {
        if (!_initialized) {
            return -1;
        }

        // 1. Espera item disponível (BLOQUEIA até haver mensagem)
        sem_wait(_semid, 1);

        // 2. Lock mutex
        sem_wait(_semid, 0);

        // 3. Pega posição atual do tail
        uint32_t tail = _region->header.tail;
        RingSlot& slot = _region->slots[tail];

        // 4. Lê dados do slot
        *src_port = slot.src_port;
        *dst_port = slot.dst_port;
        uint16_t bytes = (max_size < slot.payload_size) ? max_size : slot.payload_size;
        std::memcpy(data, slot.payload, bytes);

        // 5. Marca slot como livre
        slot.busy = 0;

        // 6. Avança tail (circular)
        _region->header.tail = (tail + 1) % RING_SIZE;

        // 7. Unlock mutex
        sem_post(_semid, 0);

        // 8. Sinaliza slot disponível
        sem_post(_semid, 2);

        return bytes;
    }

    /**
     * cleanup - Remove memória compartilhada e semáforos (chamado por Gateway ao sair)
     *
     * Deve ser chamado apenas pelo Gateway no shutdown.
     */
    static void cleanup()
    {
        if (!_initialized) {
            return;
        }

        // Desanexa memória
        if (_region != nullptr) {
            shmdt(_region);
            _region = nullptr;
        }

        // Remove memória compartilhada (apenas Gateway deve fazer isso)
        if (_shmid != -1) {
            shmctl(_shmid, IPC_RMID, NULL);
            _shmid = -1;
        }

        // Remove semáforos
        if (_semid != -1) {
            semctl(_semid, 0, IPC_RMID);
            _semid = -1;
        }

        _initialized = false;
    }

private:
    // -------------------------------------------------------------------------
    // Membros Estáticos Privados
    // -------------------------------------------------------------------------

    static int _shmid;              // Shared memory ID
    static int _semid;              // Semaphore set ID
    static RingRegion* _region;     // Ponteiro para memória compartilhada
    static bool _initialized;       // Flag de inicialização

    // -------------------------------------------------------------------------
    // Operações com Semáforos
    // -------------------------------------------------------------------------

    /**
     * sem_wait - Decrementa semáforo (bloqueia se zero)
     */
    static void sem_wait(int semid, int semnum)
    {
        struct sembuf op;
        op.sem_num = semnum;
        op.sem_op = -1;  // Decrementa
        op.sem_flg = 0;  // Bloqueia se necessário

        if (semop(semid, &op, 1) == -1) {
            throw std::runtime_error("ComponentIPCChannel::sem_wait() failed");
        }
    }

    /**
     * sem_post - Incrementa semáforo (acorda processos bloqueados)
     */
    static void sem_post(int semid, int semnum)
    {
        struct sembuf op;
        op.sem_num = semnum;
        op.sem_op = 1;   // Incrementa
        op.sem_flg = 0;

        if (semop(semid, &op, 1) == -1) {
            throw std::runtime_error("ComponentIPCChannel::sem_post() failed");
        }
    }
};

// -------------------------------------------------------------------------
// Inicialização de membros estáticos (inline para permitir em header)
// -------------------------------------------------------------------------
inline int ComponentIPCChannel::_shmid = -1;
inline int ComponentIPCChannel::_semid = -1;
inline ComponentIPCChannel::RingRegion* ComponentIPCChannel::_region = nullptr;
inline bool ComponentIPCChannel::_initialized = false;
