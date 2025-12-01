#ifndef GROUP_MANAGER_H
#define GROUP_MANAGER_H

#include <cstdint>
#include <vector>
#include <mutex>
#include <random>
#include "debug.h"

/**
 * P6: Quadrantes Espaciais
 */
enum Quadrant : uint8_t {
    QUADRANT_NONE   = 0,
    QUADRANT_NORTH  = 1,
    QUADRANT_SOUTH  = 2,
    QUADRANT_EAST   = 3,
    QUADRANT_WEST   = 4
};

inline const char* quadrant_str(Quadrant q) {
    switch (q) {
        case QUADRANT_NORTH: return "NORTH";
        case QUADRANT_SOUTH: return "SOUTH";
        case QUADRANT_EAST:  return "EAST";
        case QUADRANT_WEST:  return "WEST";
        default: return "NONE";
    }
}

/**
 * P6: GroupMember
 *
 * Representa um membro do grupo (veículo autenticado em um quadrante)
 */
struct GroupMember {
    uint32_t origin;
    uint64_t last_seen_time;
    Quadrant quadrant;

    GroupMember(uint32_t org, uint64_t time, Quadrant quad)
        : origin(org), last_seen_time(time), quadrant(quad) {}
};

/**
 * P6: GroupManager
 *
 * Gerencia membros de um grupo/quadrante, session keys, e timeouts.
 *
 * RESPONSABILIDADES:
 * - RSUs (líderes):
 *   - Gerenciam lista de membros do quadrante
 *   - Detectam timeouts (10s sem mensagem)
 *   - Geram session_key ESTÁTICA no boot
 *   - Distribuem session_key para novos membros
 *
 * - Veículos (membros):
 *   - Armazenam session_key recebida da RSU
 *   - Usam session_key para gerar/verificar MACs
 */
class GroupManager {
public:
    // Timeouts
    static constexpr uint64_t MEMBER_TIMEOUT_US = 10'000'000;  // 10 segundos

    /**
     * Construtor
     *
     * @param my_origin ID deste agente
     * @param is_rsu true se é RSU (líder fixo), false se é veículo
     * @param my_quadrant Quadrante fixo (RSU) ou inicial (veículo)
     */
    GroupManager(uint32_t my_origin, bool is_rsu, Quadrant my_quadrant)
        : _my_origin(my_origin)
        , _is_rsu(is_rsu)
        , _my_quadrant(my_quadrant)
        , _session_key(0)
    {
        if (_is_rsu) {
            // RSU gera session_key ESTÁTICA no boot
            generate_static_session_key();
        }
    }

    // ========== GERENCIAMENTO DE MEMBROS (RSU only) ==========

    /**
     * Adiciona membro ao grupo
     *
     * @param origin ID do membro
     * @param quadrant Quadrante do membro
     * @param timestamp Timestamp atual
     */
    void add_member(uint32_t origin, Quadrant quadrant, uint64_t timestamp) {
        std::lock_guard<std::mutex> lock(_mutex);

        // Verifica se já existe
        for (auto& member : _members) {
            if (member.origin == origin) {
                // Atualiza timestamp
                member.last_seen_time = timestamp;
                return;
            }
        }

        // Adiciona novo membro
        _members.emplace_back(origin, timestamp, quadrant);
        Debug::log("[GroupManager] Added member origin=", origin,
                   " to ", quadrant_str(quadrant),
                   " (total members: ", _members.size(), ")");
    }

    /**
     * Atualiza timestamp de um membro (quando recebe mensagem dele)
     *
     * @param origin ID do membro
     * @param timestamp Timestamp atual
     */
    void update_member_timestamp(uint32_t origin, uint64_t timestamp) {
        std::lock_guard<std::mutex> lock(_mutex);
        for (auto& member : _members) {
            if (member.origin == origin) {
                member.last_seen_time = timestamp;
                return;
            }
        }
    }

    /**
     * Verifica se é membro do grupo
     *
     * @param origin ID do membro
     * @return true se é membro, false caso contrário
     */
    bool is_member(uint32_t origin) const {
        std::lock_guard<std::mutex> lock(_mutex);
        for (const auto& member : _members) {
            if (member.origin == origin) {
                return true;
            }
        }
        return false;
    }

    /**
     * Remove membro do grupo
     *
     * @param origin ID do membro
     */
    void remove_member(uint32_t origin) {
        std::lock_guard<std::mutex> lock(_mutex);
        auto it = _members.begin();
        while (it != _members.end()) {
            if (it->origin == origin) {
                Debug::log("[GroupManager] Removed member origin=", origin,
                           " from ", quadrant_str(_my_quadrant));
                it = _members.erase(it);
                return;
            } else {
                ++it;
            }
        }
    }

    /**
     * Detecta e remove membros que expiraram (timeout de 10s)
     *
     * @param current_time Timestamp atual
     */
    void check_timeouts(uint64_t current_time) {
        std::lock_guard<std::mutex> lock(_mutex);
        auto it = _members.begin();
        while (it != _members.end()) {
            uint64_t elapsed = current_time - it->last_seen_time;
            if (elapsed > MEMBER_TIMEOUT_US) {
                Debug::log("[GroupManager] Member origin=", it->origin,
                           " TIMED OUT (", elapsed / 1000000, "s without message)");
                it = _members.erase(it);
            } else {
                ++it;
            }
        }
    }

    // ========== SESSION KEY MANAGEMENT ==========

    /**
     * Gera session_key ESTÁTICA para o quadrante (RSU only)
     *
     * Cada quadrante tem uma chave diferente, mas a chave é estática
     * (não muda durante a execução).
     */
    void generate_static_session_key() {
        // Gera chave baseada no quadrante e origin
        // Simples mas determinístico para o mesmo quadrante
        _session_key = 0xDEADBEEF ^ (_my_quadrant << 24) ^ (_my_origin << 16);

        // Adiciona componente aleatório para variar entre execuções
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<uint32_t> dis(0, 0xFFFFFF);
        _session_key ^= dis(gen);

        Debug::log("[GroupManager] Generated STATIC session_key=0x",
                   std::hex, _session_key, std::dec,
                   " for ", quadrant_str(_my_quadrant));
    }

    /**
     * Define session_key (usado por veículos ao receber KEY_DISTRIBUTION)
     *
     * @param key Session key recebida da RSU
     */
    void set_session_key(uint32_t key) {
        _session_key = key;
        Debug::log("[GroupManager] Received session_key=0x",
                   std::hex, key, std::dec,
                   " for ", quadrant_str(_my_quadrant));
    }

    /**
     * Retorna session_key atual
     *
     * @return Session key (0 se não autenticado)
     */
    uint32_t get_session_key() const {
        return _session_key;
    }

    // ========== GETTERS ==========

    /**
     * Verifica se é líder do grupo (RSU)
     *
     * @return true se é RSU (líder), false se é veículo
     */
    bool is_leader() const {
        return _is_rsu;
    }

    /**
     * Retorna quadrante atual
     *
     * @return Quadrante (1-4)
     */
    Quadrant get_my_quadrant() const {
        return _my_quadrant;
    }

    /**
     * Define novo quadrante (usado por veículos ao migrar)
     *
     * @param new_quadrant Novo quadrante (1-4)
     */
    void set_my_quadrant(Quadrant new_quadrant) {
        _my_quadrant = new_quadrant;
        Debug::log("[GroupManager] Changed to quadrant ", quadrant_str(new_quadrant));
    }

    /**
     * Retorna número de membros no grupo (RSU only)
     *
     * @return Número de membros
     */
    size_t member_count() const {
        std::lock_guard<std::mutex> lock(_mutex);
        return _members.size();
    }

    /**
     * Retorna cópia da lista de membros (RSU only)
     *
     * @return Vetor com todos os membros
     */
    std::vector<GroupMember> get_members() const {
        std::lock_guard<std::mutex> lock(_mutex);
        return _members;
    }

private:
    uint32_t _my_origin;               // ID deste agente
    bool _is_rsu;                      // true = RSU (líder), false = veículo
    Quadrant _my_quadrant;             // Quadrante atual
    uint32_t _session_key;             // Chave de sessão do quadrante

    // Lista de membros (apenas RSUs mantêm isto)
    std::vector<GroupMember> _members;
    mutable std::mutex _mutex;
};

#endif // GROUP_MANAGER_H
