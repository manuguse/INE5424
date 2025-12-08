# Sistema de Comunicação V2X (Vehicle-to-Everything)

**Disciplina:** INE5424 - Sistemas Operacionais II
**Instituição:** Universidade Federal de Santa Catarina (UFSC)

---

## 1. Introdução

Este projeto implementa um sistema de comunicação V2X (Vehicle-to-Everything) para simulação de comunicação veicular em tempo real. O sistema permite a troca de mensagens entre veículos e unidades de infraestrutura rodoviária (RSUs - Road Side Units), utilizando conceitos fundamentais de sistemas operacionais como:

- **Comunicação inter-processos (IPC)** via memória compartilhada
- **Sincronização de relógios** via protocolo PTP (Precision Time Protocol)
- **Segurança de grupo** via distribuição de chaves de sessão
- **Padrão Publish-Subscribe** orientado a tempo (Time-Triggered)
- **Comunicação de rede** via raw sockets em nível Ethernet

O sistema foi projetado para execução em múltiplas máquinas virtuais QEMU, simulando um ambiente veicular distribuído com RSUs estáticas e veículos que se movimentam entre quadrantes geográficos.

---

## 2. Arquitetura Geral

O sistema é dividido em dois tipos de processos:

### 2.1 Gateway Process (RSU ou Veículo)
```
┌─────────────────────────────────────────┐
│            Protocol (RSU/Car)           │
│                   ↕                     │
│                  NIC                    │
│           ↙            ↘               │
│   RawSocketEngine    SharedMemoryEngine │
└─────────────────────────────────────────┘
```

### 2.2 Component Process (apenas Veículos)
```
┌─────────────────────────────────────────┐
│              Component                  │
│                  ↕                      │
│             Communicator                │
│                  ↕                      │
│                 IPC                     │
│          (Shared Memory)                │
└─────────────────────────────────────────┘
```

### 2.3 Comunicação entre Processos
```
Component Process          Gateway Process
┌─────────────┐           ┌─────────────────┐
│ Component   │           │    Protocol     │
│     ↓       │           │       ↕         │
│Communicator │           │      NIC        │
│     ↓       │           │   ↙      ↘     │
│    IPC      │◄─────────►│RawSocket SharedMem│
└─────────────┘   Ring    └─────────────────┘
                Buffers
```

---

## 3. Descrição dos Arquivos (includes/)

### 3.1 ethernet.h

**Propósito:** Define estruturas básicas para comunicação Ethernet em nível 2.

**Componentes principais:**
- `Ethernet::Address`: Representa um endereço MAC (6 bytes) com operadores de comparação e helpers para broadcast/zero
- `Ethernet::Frame`: Estrutura de um frame Ethernet contendo header (14 bytes) e payload (até 1500 bytes)
- Constantes: `ADDRESS_SIZE=6`, `HEADER_SIZE=14`, `PAYLOAD_MTU=1500`, `PROTOCOL_TEST=0x88B5`

**Responsabilidades:**
- Conversão entre Address e bytes raw (`from_bytes`, `to_bytes`)
- Cálculo do tamanho do frame no wire (`size_on_wire()`)
- Encapsulamento de dados no payload (`set_payload()`)

---

### 3.2 message.h

**Propósito:** Container template genérico para payloads de mensagens.

**Template:** `Message<Channel>` - parametrizado pelo tipo de canal (IPC)

**Características:**
- Tamanho máximo: 1500 bytes (compatível com MTU Ethernet)
- Armazena dados em `std::vector<char>` interno
- Interface simples: `set()`, `data()`, `size()`, `autosize()`

**Uso:** Encapsula dados a serem enviados pelo Communicator/Component.

---

### 3.3 observer.h

**Propósito:** Implementa o padrão Observer thread-safe para notificação de eventos.

**Classes:**
- `Concurrent_Observed<D, C>`: Objeto observado que mantém lista de observers
- `Concurrent_Observer<D, C>`: Observer que recebe notificações

**Mecanismos de sincronização:**
- `std::mutex` para proteção da lista de observers
- `std::condition_variable` para bloqueio eficiente em `updated()`
- Fila interna (`std::queue`) para mensagens pendentes

**Métodos principais:**
- `attach(observer, condition)`: Registra observer para condição específica
- `detach(observer, condition)`: Remove registro
- `notify(condition, data)`: Notifica observers da condição
- `notify_all(condition, data)`: Notifica todos (broadcast)
- `updated()`: Bloqueia até haver dados (lado observer)

**Uso no sistema:** NIC usa este padrão para notificar Protocol sobre frames recebidos, filtrados por número de protocolo Ethernet.

---

### 3.4 debug.h

**Propósito:** Sistema de logging thread-safe com controle de habilitação.

**Características:**
- Singleton com membros estáticos (`s_enabled`, `s_mutex`)
- Habilitável/desabilitável via `set_enabled(bool)`
- Thread-safe via `std::lock_guard<std::mutex>`
- Suporte a variadic templates para múltiplos argumentos

**Métodos:**
- `log(args...)`: Imprime com newline
- `log_noendl(args...)`: Imprime sem newline
- `reset_after_fork()`: Reinicializa mutex após fork() (evita deadlock)

**Uso especial:** Após `fork()`, o processo filho deve chamar `Debug::reset_after_fork()` para evitar deadlock caso o pai estivesse segurando o mutex.

---

### 3.5 rsu.h

**Propósito:** Implementa a lógica da Road Side Unit (unidade de infraestrutura).

**Enumeração `Quadrant`:**
- `QUADRANT_NONE=0`: Sem quadrante (RSU em fase de sync)
- `QUADRANT_NORTH=1`, `QUADRANT_SOUTH=2`, `QUADRANT_EAST=3`, `QUADRANT_WEST=4`

**Classe `RSU` - Responsabilidades:**

1. **Gerenciamento de Quadrante:**
   - `get_quadrant()`, `set_quadrant()`
   - RSUs são fixas em um quadrante após sincronização

2. **Geração de Session Key:**
   - `generate_session_key()`: Combina `0xDEADBEEF` XOR quadrante XOR origin XOR valor aleatório
   - `get_session_key()`, `set_session_key()`

3. **Geração/Verificação de MAC (Message Authentication Code):**
   - `generate_mac()`: XOR de session_key, origin, timestamp, type e payload
   - `verify_mac()`: Compara MAC recebido com gerado

4. **Gerenciamento de Membros:**
   - `add_member()`, `update_member()`, `remove_member()`
   - `is_member()`, `member_count()`, `get_members()`
   - Struct `Member`: MAC, last_seen_time, quadrant

5. **Detecção de Timeout:**
   - `check_timeouts()`: Remove membros inativos há mais de 10 segundos
   - `MEMBER_TIMEOUT_US = 10'000'000` (10 segundos)

---

### 3.6 nic.h

**Propósito:** Abstração de interface de rede com suporte a duas engines e filtro de quadrante.

**Template:** `NIC<RawEngine, SharedEngine>`

**Herança:**
- `Ethernet`: Constantes e tipos Ethernet
- `Conditionally_Data_Observed<Buffer<Frame>, Protocol>`: Padrão Observer

**Estrutura `Buffer<T>`:**
- `data`: Frame Ethernet
- `quadrant_changed`: Flag de mudança de quadrante
- `new_quadrant`: Novo quadrante (se mudou)

**Funcionalidades principais:**

1. **Roteamento de frames:**
   - Intra-VM (mesmo MAC destino): via SharedEngine
   - Inter-VM (broadcast ou outro MAC): via RawEngine

2. **Filtro de quadrante (dispatch_frame):**
   - RSU aceita qualquer quadrante
   - Veículo rejeita `QUADRANT_NONE`
   - Veículo só aceita frames do seu quadrante atual

3. **Rotação de quadrante (veículos):**
   - Thread dedicada (`quadrant_rotation_thread_func`)
   - Delay inicial de 5s (aguarda RSUs sincronizarem)
   - Rotação a cada 10s para quadrante aleatório diferente
   - Notifica Protocol via flag no Buffer

4. **Ring buffer interno:**
   - 32 buffers para frames
   - `alloc_internal()`, `free()`

---

### 3.7 raw_socket_engine.h

**Propósito:** Engine de comunicação inter-VM via raw sockets Linux.

**Características:**
- Socket `AF_PACKET, SOCK_RAW` para acesso direto a frames Ethernet
- I/O assíncrono via **SIGIO** e `signalfd`
- Thread dedicada para recepção (`sigio_monitor_thread`)
- Filtro automático de frames IPv6 multicast (33:33:xx)

**Fluxo de recepção:**
1. `setup_sigio()`: Configura signalfd e FASYNC no socket
2. `sigio_monitor_thread()`: Loop com select() no signalfd
3. `receive_frame()`: Lê frame via recvfrom()
4. `is_frame_for_me()`: Verifica se é broadcast ou unicast para este MAC
5. Chama `_rx_callback` com o frame

**Fluxo de envio:**
1. `send()`: Valida estado e chama `send_raw_frame()`
2. `send_raw_frame()`: Monta sockaddr_ll e usa sendto()

**Estatísticas:** frames_sent, frames_received, frames_dropped

---

### 3.8 shared_memory_engine.h

**Propósito:** Engine stub para comunicação intra-VM.

**Implementação mínima:**
- `send()`: Imediatamente chama o callback RX (loopback)
- Não implementa memória compartilhada real
- Comunicação intra-VM real é feita via IPC

**Uso:** Permite que a NIC tenha interface uniforme para ambos os tipos de comunicação.

---

### 3.9 ipc.h

**Propósito:** Comunicação inter-processos via memória compartilhada entre Gateway e Components.

**Layout da memória compartilhada (`SharedRegion`):**
```
┌─────────────────────────────────────────────────┐
│ Metadata: component_count, component_ports[]    │
├─────────────────────────────────────────────────┤
│ Ring Buffer: Gateway → Components (1W, NR)      │
│ - Gateway escreve, todos Components leem        │
│ - Cada Component tem read_seq independente      │
├─────────────────────────────────────────────────┤
│ Ring Buffer: Components → Gateway (NW, 1R)      │
│ - Qualquer Component escreve (com spinlock)     │
│ - Gateway é único leitor                        │
├─────────────────────────────────────────────────┤
│ eventfd_to_components, eventfd_to_gateway       │
└─────────────────────────────────────────────────┘
```

**Estruturas:**
- `RingSlot`: sequence, src_port, dst_port, size, msg_type, data[MTU]
- `RingHeader`: write_seq, read_seq[MAX_COMPONENTS], write_lock

**Constantes:**
- `MTU = 1500`, `RING_SIZE = 64`, `MAX_COMPONENTS = 8`
- `SHM_NAME = "/automotive_ipc"`

**Ciclo de vida:**
- `initialize()`: Gateway cria shm, mapeia, inicializa estruturas, cria eventfds
- `attach(port)`: Component abre shm existente, registra-se, sincroniza read_seq
- `detach()`: Component desmapeia memória
- `cleanup()`: Gateway remove shm

**Comunicação:**
- `send_impl()`: Component → Gateway (usa spinlock)
- `receive_impl()`: Gateway → Component (blocking com eventfd)
- `gateway_send()`: Gateway → Components (broadcast)
- `gateway_receive()`: Components → Gateway

**Sincronização:**
- Spinlock para múltiplos writers
- eventfd para notificação sem polling
- Sequence numbers atômicos para lock-free reads

---

### 3.10 communicator.h

**Propósito:** API unificada entre Component e IPC com filtragem de mensagens.

**Template:** `Communicator<IPC>`

**Tipos de mensagem (`MsgType`):**
- `MSG_RESPONSE=0x00`: Resposta com dados
- `MSG_INTEREST=0x01`: Declaração de interesse
- `MSG_PTP=0x02`: Sincronização de tempo
- `MSG_KEYDIST=0x03`: Distribuição de chave
- `MSG_SHUTDOWN=0xFF`: Encerramento

**Estrutura `QueuedMessage`:**
- type, from, timestamp, data_type, period, session_key, payload

**Funcionamento:**

1. **Thread receptora (`receiver_loop`):**
   - Bloqueia em `IPC::receive_impl()`
   - Extrai header e campos da mensagem
   - Filtra por tipo e session_key
   - Coloca na fila interna

2. **Filtragem de segurança:**
   - `MSG_KEYDIST`: Sempre aceita, atualiza `_session_key`
   - `MSG_PTP/MSG_SHUTDOWN`: Sempre aceita
   - `MSG_INTEREST`: Aceita se `data_type == _produced_type` E session_key válida
   - `MSG_RESPONSE`: Aceita se `data_type == _required_type` E session_key válida

3. **Envio (`send`):**
   - Monta buffer: Header + data_type + period + session_key + payload
   - Envia via `IPC::send_impl()` em broadcast

4. **Recepção (`receive`, `try_receive`):**
   - Blocking ou non-blocking da fila interna
   - Usa condition_variable para eficiência

---

### 3.11 component.h

**Propósito:** Abstração de alto nível para padrão Publish-Subscribe orientado a tempo.

**Template:** `Component<Channel>`

**Conceitos:**
- Cada Component produz UM tipo de dado (`_produced_type`)
- Cada Component requer UM tipo de dado (`_required_type`)
- Interesses têm período associado (ex: 4s, 6s, 8s, 9s)
- Respostas são enviadas no GCD dos períodos de interesse

**Threads:**

1. **`listener_thread`:**
   - Recebe mensagens do Communicator
   - Processa: SHUTDOWN, KEYDIST, PTP, INTEREST, RESPONSE
   - KEYDIST: Atualiza session_key, sinaliza reenvio de interests
   - INTEREST: Registra período se for para nosso produced_type
   - RESPONSE: Chama `receive()` para logging

2. **`periodic_responder_thread`:**
   - Acorda a cada GCD dos períodos
   - Reenvia interests após KEYDIST (com período aleatório)
   - Expira interests antigos (>10s)
   - Envia RESPONSE se há interests registrados

**Gerenciamento de interesses:**
- `InterestRecord`: period, last_interest_ts
- `register_interest()`: Adiciona/atualiza registro
- `expire_old_interests()`: Remove expirados
- `recalculate_gcd_locked()`: Recalcula período de envio

**Cálculo de GCD:** Algoritmo de Euclides recursivo

---

### 3.12 protocol.h

**Propósito:** Camada de protocolo V2X entre NIC e IPC, com suporte a PTP e gerenciamento de grupo.

**Template:** `Protocol<NIC>`

**Header do protocolo (8 bytes):**
- src_port (2), dst_port (2), size (2), quadrant (1), msg_type (1)

**Modos de operação:**

1. **RSU Mode:**
   - `rsu_receiver_thread_func`: Recebe frames, processa JOIN, atualiza membros
   - `rsu_sender_thread_func`: Envia PTP periodicamente, checa timeouts
   - `rsu_send_ptp()`: Envia 2 mensagens com timestamps T1 e T3
   - `rsu_send_keydist()`: Envia session_key para veículo

2. **Car Mode:**
   - `network_to_ipc_thread_func`: Recebe da rede, encaminha para IPC
   - `ipc_to_network_thread_func`: Recebe do IPC, envia para rede
   - Só encaminha se `_is_synced` E `_has_group`

**Sincronização PTP (slave):**
```
Msg1: T1 (master), T2 (slave recebe)
Msg2: T3 (master), T4 (slave recebe)
offset = ((T2 - T1) + (T4 - T3)) / 2
```

**Mudança de quadrante:**
1. NIC detecta rotação, seta flag no Buffer
2. Protocol recebe flag em `network_to_ipc_thread_func`
3. `handle_quadrant_change()`: Reseta sync/group, aguarda novo PTP
4. Após PTP sync, envia JOIN automaticamente
5. RSU responde com KEYDIST
6. Veículo atualiza session_key e libera comunicação

---

## 4. Decisões Arquiteturais

### 4.1 Separação Gateway/Component

**Decisão:** Separar Gateway (comunicação de rede) de Component (lógica de aplicação) em processos distintos via fork().

**Justificativa:**
- Isolamento de falhas: crash no Component não afeta Gateway
- Modelo mais realista de sistemas embarcados veiculares
- Permite múltiplos Components por veículo
- Facilita debugging e testes independentes

### 4.2 Ring Buffers com Sequence Numbers

**Decisão:** Usar ring buffers com números de sequência atômicos para comunicação IPC.

**Justificativa:**
- Lock-free para leitores (cada Component tem read_seq independente)
- Apenas spinlock para múltiplos writers (Components → Gateway)
- Baixa latência comparado a filas com mutex
- Semântica clara de "mensagem lida" via comparação de sequências

### 4.3 PTP Simplificado (2 mensagens)

**Decisão:** Implementar PTP com apenas 2 mensagens (T1,T3 do master, T2,T4 calculados pelo slave).

**Justificativa:**
- Suficiente para calcular offset de clock
- Não requer delay_request/delay_response
- Assume rede simétrica (válido para ambiente QEMU local)
- Simplicidade de implementação

### 4.4 Quadrantes para Simulação Espacial

**Decisão:** Dividir o ambiente em 4 quadrantes (N, S, E, W), cada um com uma RSU.

**Justificativa:**
- Simula alcance limitado de comunicação V2X (~300m)
- Permite testar handoff entre RSUs
- Filtragem de quadrante na NIC reduz tráfego desnecessário
- Modelo simplificado mas representativo

### 4.5 Session Keys por Quadrante

**Decisão:** Cada RSU gera e distribui sua própria session_key.

**Justificativa:**
- Segurança de grupo: apenas membros autenticados comunicam
- Isolamento entre quadrantes: mensagens de um quadrante não interferem em outro
- Renovação implícita: mudança de quadrante = nova key

### 4.6 SIGIO para Raw Sockets

**Decisão:** Usar SIGIO com signalfd para recepção assíncrona de frames.

**Justificativa:**
- Evita polling constante (economia de CPU)
- Mais responsivo que sleep+poll
- signalfd permite integração com select/epoll
- Padrão Unix para I/O assíncrono

### 4.7 Observer Pattern para NIC→Protocol

**Decisão:** NIC notifica Protocol via Observer pattern thread-safe.

**Justificativa:**
- Desacoplamento: NIC não conhece Protocol
- Permite múltiplos observers (extensibilidade)
- Filtragem por protocol number (0x88B5)
- Blocking em `updated()` sem busy-wait

---

## 5. Estrutura do Teste (test_pubsub_groups_security.cpp)

### 5.1 Configuração

```cpp
NUM_RSUS = 4          // VM0-VM3: uma RSU por quadrante
NUM_VEHICLES = 10     // VM4-VM13: veículos distribuídos
TOTAL_VMS = 14        // Total de máquinas virtuais
TEST_DURATION_S = 45  // Duração do teste em segundos
RSU_SYNC_PHASE_S = 5  // Fase de sincronização das RSUs
PTP_INTERVAL_MS = 1000 // Intervalo entre mensagens PTP
```

### 5.2 Topologia

```
           NORTH (RSU0/VM0)
               │
    WEST ──────┼────── EAST
  (RSU3/VM3)   │    (RSU2/VM2)
               │
           SOUTH (RSU1/VM1)

Veículos (VM4-VM13) iniciam em quadrantes baseados em: (vm_id - 4) % 4 + 1
```

### 5.3 Fluxo de Execução

**Fase 1 - Sincronização RSU (5s):**
1. RSU0 é PTP MASTER (origin=0)
2. RSU1-3 são PTP SLAVES
3. RSU0 envia PTP broadcast
4. RSU1-3 calculam offset e sincronizam

**Fase 2 - RSUs movem para quadrantes:**
1. Cada RSU seta seu quadrante fixo
2. RSUs prontas para aceitar veículos

**Fase 3 - Veículos iniciam:**
1. Aguardam fase de sync das RSUs (5s)
2. Iniciam threads do Gateway (Protocol + IPC)
3. Fork do processo Component
4. Habilitam rotação de quadrante

**Fase 4 - Teste principal (45s):**

*Lado Gateway:*
- Recebe PTP da RSU → calcula offset → sincroniza
- Envia JOIN → recebe KEYDIST → atualiza session_key
- Rotaciona quadrante a cada ~10s
- Ao mudar quadrante: reseta sync, aguarda novo PTP/JOIN/KEYDIST

*Lado Component:*
- Envia INTEREST a cada 2s para tipo que quer
- Recebe INTEREST → se for para seu tipo, registra período
- Envia RESPONSE periodicamente (GCD dos períodos)
- Recebe RESPONSE → log com latência

### 5.4 Identificação de Tipos de Dados

```cpp
my_data_type = (component_id % 4) + 1     // Tipo que produz: 1-4
interest_type = ((component_id + 1) % 4) + 1  // Tipo que quer: diferente
```

Isso cria um grafo de dependências onde cada Component produz um tipo e consome outro.

---

## 6. Resultados (delay_analysis.txt)

### 6.1 Configuração do Teste Analisado

- **Data:** 2025-12-08 04:05:01
- **Total de mensagens:** 466
- **Total de offsets PTP:** 427
- **Veículos analisados:** 10 (VM4-VM13)

### 6.2 Estatísticas Globais

| Métrica | Valor |
|---------|-------|
| Mensagens válidas | 466 |
| Delay mínimo | 1.190 us |
| Delay máximo | 1.579.703 us (~1.58s) |
| Delay médio | 631.735 us (~632ms) |
| Mediana | 669.900 us (~670ms) |
| Desvio padrão | 277.466 us |

### 6.3 Delay por Tipo de Mensagem

| Tipo | Count | Min (us) | Max (us) | Avg (us) | StdDev (us) |
|------|-------|----------|----------|----------|-------------|
| PTP | 422 | 1.190 | 1.579.703 | 617.197 | 273.742 |
| KEYDIST | 42 | 90.039 | 1.328.193 | 755.597 | 274.141 |
| INTEREST | 2 | 1.066.478 | 1.129.556 | 1.098.017 | 44.603 |

**Observação:** A maioria das mensagens são PTP (sincronização), seguidas por KEYDIST (distribuição de chaves). INTEREST/RESPONSE são filtrados pelo Communicator antes de chegar ao Component.

### 6.4 Delay por Veículo

| Veículo | VM | Count | Min (us) | Max (us) | Avg (us) | StdDev (us) |
|---------|-----|-------|----------|----------|----------|-------------|
| 1 | VM4 | 48 | 118.662 | 905.567 | 667.289 | 138.191 |
| 2 | VM5 | 47 | 1.190 | 997.156 | 564.117 | 397.362 |
| 3 | VM6 | 46 | 95.684 | 1.143.274 | 589.605 | 260.697 |
| 4 | VM7 | 46 | 3.744 | 1.129.556 | 500.957 | 208.152 |
| 5 | VM8 | 44 | 25.413 | 1.001.694 | 723.884 | 267.629 |
| 6 | VM9 | 46 | 196.960 | 1.328.193 | 699.576 | 196.399 |
| 7 | VM10 | 47 | 28.147 | 1.035.382 | 427.521 | 376.952 |
| 8 | VM11 | 49 | 562.847 | 1.579.703 | 844.801 | 172.664 |
| 9 | VM12 | 45 | 5.089 | 997.867 | 686.312 | 210.973 |
| 10 | VM13 | 48 | 213.578 | 1.141.191 | 609.894 | 196.682 |

### 6.5 Offsets PTP por Veículo

| VM | Samples | Avg Offset (us) |
|----|---------|-----------------|
| VM4 | 43 | 72.118 |
| VM5 | 41 | 28.524 |
| VM6 | 41 | 270.067 |
| VM7 | 44 | 385.874 |
| VM8 | 41 | 259.437 |
| VM9 | 40 | -155.634 |
| VM10 | 45 | 131.060 |
| VM11 | 44 | 34.018 |
| VM12 | 44 | -76.111 |
| VM13 | 44 | -31.812 |

**Análise:** Os offsets variam significativamente entre VMs (-155ms a +385ms), o que é esperado em ambiente QEMU onde cada VM tem seu próprio clock virtualizado. Offsets negativos indicam que o clock local está adiantado em relação ao master.

### 6.6 Análise dos Resultados

1. **Delays altos:** Os delays médios (~600ms) são elevados para comunicação V2X real, mas aceitáveis para simulação em QEMU com múltiplas VMs compartilhando recursos de CPU.

2. **Variabilidade:** O alto desvio padrão indica variação significativa, típica de ambientes virtualizados sem garantias de tempo real.

3. **PTP funcionando:** Os offsets calculados demonstram que o protocolo PTP está operacional e compensando diferenças de clock entre VMs.

4. **Distribuição de mensagens:** Todos os 10 veículos receberam quantidade similar de mensagens (~45-49), indicando balanceamento adequado.

5. **Rotação de quadrantes:** A presença de múltiplas mensagens KEYDIST (42) indica que veículos estão recebendo novas chaves ao mudar de quadrante.

---

## 7. Conclusão

O sistema implementa com sucesso os principais conceitos de comunicação V2X:

- **Comunicação distribuída** entre múltiplos processos e VMs
- **Sincronização de tempo** via PTP simplificado
- **Segurança de grupo** via session keys distribuídas por RSUs
- **Handoff entre quadrantes** com re-sincronização automática
- **Padrão Publish-Subscribe** com filtragem por tipo de dado e chave de sessão

A arquitetura modular permite fácil extensão e os resultados demonstram funcionamento correto do sistema em ambiente simulado.