# Instruções Completas: Biblioteca de Comunicação para Sistemas Autônomos Críticos
## INE5424 - Sistemas Operacionais II - 2025/2

---

# PARTE I: VISÃO GERAL DO PROJETO

## 1. Introdução

Este projeto consiste no desenvolvimento de uma **biblioteca de comunicação confiável e segura** para sistemas autônomos críticos, ambientada no cenário de **veículos autônomos**. A biblioteca implementa uma pilha de protocolos de comunicação completa (camadas 2-4) que permite tanto comunicação **inter-VM** (entre veículos) quanto **intra-VM** (entre componentes de um veículo).

### 1.1. Contexto e Motivação

Veículos autônomos operam em ambientes dinâmicos e críticos onde:
- A **comunicação deve ser confiável** e de baixa latência
- Múltiplos **componentes** (sensores, fusores, modelos de ML) precisam trocar dados dentro do veículo
- Veículos precisam se comunicar entre si (**V2V - Vehicle-to-Vehicle**)
- A **sincronização temporal** é crítica para fusão sensorial e coordenação
- **Segurança** é essencial para prevenir ataques e garantir integridade

### 1.2. Requisitos Globais

1. **Linguagem**: C++17 usando apenas **libc** e **C++ Standard Library** em plataforma **POSIX**
2. **Modelagem de Veículos**: Cada veículo = 1 **VM QEMU**
3. **Modelagem de Componentes**: Cada componente = 1 **processo POSIX** dentro da VM
4. **Comunicação Física**: Sempre **broadcast** (FF:FF:FF:FF:FF:FF) via Ethernet raw sockets
5. **Domínios de Colisão**: Modelados por VLANs distintas
6. **API Unificada**: Mesma interface para veículos e componentes
7. **Tamanho de Mensagens**: Menor que MTU (1500 bytes), sem fragmentação
8. **Eventos Assíncronos**: Tratados via padrão **Observer × Observed**
9. **Propagação Imediata**: Eventos de recepção propagados instantaneamente à pilha (SEM polling)

---

## 2. Arquitetura Geral

### 2.1. Topologia

#### **P1-P5 (Sem Quadrantes):**

```
┌──────────────────────────────────────────────────────────────┐
│                    REDE VIRTUAL ETHERNET                      │
│                   (Broadcast FF:FF:FF:FF:FF:FF)              │
└──────────────────────────────────────────────────────────────┘
    │         │         │         │         │
┌───▼───┐ ┌──▼───┐ ┌──▼───┐ ┌──▼───┐ ┌──▼───┐
│  VM0  │ │ VM1  │ │ VM2  │ │ VM3  │ │ VM4  │
│ (RSU) │ │(Car1)│ │(Car2)│ │(Car3)│ │(Car4)│
└───────┘ └──────┘ └──────┘ └──────┘ └──────┘
```

**5 VMs Total:**
- **VM0**: RSU (PTP Master, Infraestrutura)
- **VM1-VM4**: Carros (PTP Slaves)

**MACs Fixos (P1-P5):**
- VM0 (RSU): `52:54:00:12:34:10`
- VM1 (Car1): `52:54:00:12:34:11`
- VM2 (Car2): `52:54:00:12:34:12`
- VM3 (Car3): `52:54:00:12:34:13`
- VM4 (Car4): `52:54:00:12:34:14`

---

#### **P6 (Com Quadrantes):**

```
┌────────────────────────────────────────────────────────────────┐
│                   REDE VIRTUAL ETHERNET                         │
│                  (Broadcast FF:FF:FF:FF:FF:FF)                 │
└────────────────────────────────────────────────────────────────┘
    │       │       │       │       │      │      │      │      │
┌───▼───┐┌──▼───┐┌──▼───┐┌──▼───┐┌──▼──┐┌──▼──┐┌──▼──┐┌──▼──┐┌──▼──┐
│  VM0  ││ VM1  ││ VM2  ││ VM3  ││ VM4 ││ VM5 ││ VM6 ││ VM7 ││ VM8 │
│ RSU   ││ RSU  ││ RSU  ││ RSU  ││Car1 ││Car2 ││Car3 ││Car4 ││Car5 │
│Quad 1 ││Quad 2││Quad 3││Quad 4││     ││     ││     ││     ││     │
└───────┘└──────┘└──────┘└──────┘└─────┘└─────┘└─────┘└─────┘└─────┘
```

**9 VMs Total:**
- **VM0-VM3**: RSUs (4), uma por quadrante (PTP Masters, Líderes)
- **VM4-VM8**: Carros (5), migram entre quadrantes

**MACs Fixos (P6):**
- VM0 (RSU Q1): `52:54:00:12:34:10`
- VM1 (RSU Q2): `52:54:00:12:34:11`
- VM2 (RSU Q3): `52:54:00:12:34:12`
- VM3 (RSU Q4): `52:54:00:12:34:13`
- VM4 (Car1): `52:54:00:12:34:14`
- VM5 (Car2): `52:54:00:12:34:15`
- VM6 (Car3): `52:54:00:12:34:16`
- VM7 (Car4): `52:54:00:12:34:17`
- VM8 (Car5): `52:54:00:12:34:18`

### 2.2. Pilha de Camadas

#### **Inter-VM (Raw Socket):**

```
┌─────────────────────────────────────────────────────┐
│              APPLICATION LAYER                       │
│  Component (Producer/Consumer, Pub/Sub)             │
└───────────────────┬─────────────────────────────────┘
                    │ declare_interest(), receive_response()
┌───────────────────▼─────────────────────────────────┐
│           TRANSPORT/SESSION LAYER                    │
│  Communicator (Endpoint API)                        │
└───────────────────┬─────────────────────────────────┘
                    │ send(Message), receive(Message)
┌───────────────────▼─────────────────────────────────┐
│             NETWORK LAYER                            │
│  Protocol (Routing, Ports, PTP, Security)           │
└───────────────────┬─────────────────────────────────┘
                    │ send(mac, port, data), attach(observer, port)
┌───────────────────▼─────────────────────────────────┐
│            DATA LINK LAYER                           │
│  NIC (Frame Assembly, Engine Abstraction)           │
└───────────────────┬─────────────────────────────────┘
                    │ send(mac, ethertype, data), attach(observer, ethertype)
┌───────────────────▼─────────────────────────────────┐
│           PHYSICAL LAYER                             │
│  RawSocketEngine (AF_PACKET)                        │
└─────────────────────────────────────────────────────┘
                    ↓
                  eth0
```

#### **Intra-VM (IPC + Loopback):**

```
Component Process 1         Component Process 2         Component Process N
       ↓                           ↓                           ↓
  Communicator                 Communicator                Communicator
       ↓                           ↓                           ↓
   ═══════════════════════════════════════════════════════════════════
   ║               IPC LAYER (System V - shmget/semget)              ║
   ║  ComponentIPCChannel (C2S/S2C rings per component)             ║
   ╚═══════════════════════════════════════════════════════════════════
                                   ↕ (Observer/Observed - SEM POLLING!)
   ┌─────────────────────────────────────────────────────────────────┐
   │                    GATEWAY PROCESS                               │
   │                    Protocol (Main)                               │
   │                         ↓                                        │
   │                       NIC                                        │
   │              ┌─────────┴─────────┐                              │
   │              ↓                   ↓                               │
   │     RawSocketEngine     SharedMemoryEngine                      │
   │              ↓                   ↓                               │
   └──────────────┼───────────────────┼───────────────────────────────┘
                  ↓                   ↓
                eth0             loopback
                                (envia de volta
                                 para NIC)
```

**IMPORTANTE:**
- **SharedMemoryEngine** é apenas **loopback** (NIC → NIC)
- **IPC real** é **ComponentIPCChannel** (System V IPC entre processos)
- **SEM POLLING**: Observer/Observed com semáforos

### 2.3. Comunicação Intra-VM Detalhada

A comunicação intra-VM ocorre em **duas camadas distintas**:

#### **Camada IPC (ComponentIPCChannel):**
Liga **Communicators** (processos componentes) ↔ **Protocol** (processo gateway).

**Características:**
- System V IPC (shmget/semget)
- Rings C2S (Component-to-Server) e S2C (Server-to-Component) **por componente**
- Observer/Observed para notificação instantânea (SEM polling!)
- **Proteção de threads**: Cada Communicator só acessa sua própria ring

#### **Camada Loopback (SharedMemoryEngine):**
Permite NIC enviar frames para si mesmo (teste local).

**Características:**
- **NÃO faz IPC entre processos!**
- Apenas **NIC → NIC** (mesmo processo)
- Usado para testes e mensagens locais

**Fluxo de Envio (Componente → Rede):**
```
1. Communicator.send(msg)
2. → ComponentIPCChannel.write_c2s(msg)  // Escreve em C2S ring
3. → Protocol observa C2S (sem polling!)  // Semáforo acorda
4. → Protocol.send_impl(msg)
5. → NIC.send(frame)
6. → RawSocketEngine.send(frame) → eth0
```

**Fluxo de Recepção (Rede → Componente):**
```
1. RawSocketEngine.receive(frame) ← eth0
2. → NIC.notify(ethertype, frame)
3. → Protocol.update(frame)
4. → Protocol extrai dst_port
5. → ComponentIPCChannel.write_s2c(dst_port, frame)
6. → Communicator observa S2C (sem polling!)  // Semáforo acorda
7. → Communicator.receive(msg)
```

---

## 3. Etapas do Projeto (P1-P6)

### P1: Preparação do Cenário (Inter-VM Básico)

**Objetivo:** Comunicação básica entre VMs via raw sockets

**Mensagens:**
```
M = {.*}  // Array de bytes simples
```

**Implementar:**
- `RawSocketEngine`: AF_PACKET, SOCK_RAW, ETH_P_ALL
- `NIC`: Envio/recepção de frames Ethernet
- Broadcast físico obrigatório (FF:FF:FF:FF:FF:FF)

**Testar:**
- 5 VMs em rede virtual
- Envio/recepção de frames simples

---

### P2: Observer Pattern (Propagação Imediata)

**Objetivo:** Eventos de recepção propagados **instantaneamente** (sem polling)

**Implementar:**
- `Concurrent_Observer` / `Concurrent_Observed`
- Semáforos para desacoplamento
- `NIC` como `Observed`, notifica observers por `ethertype`
- Thread de recepção bloqueante em `recv()` → notifica observers

**Importante:**
- **NÃO usar polling!**
- Thread bloqueia em `recv()`, quando frame chega → `notify(ethertype, buffer)`
- Observers acordam via semáforo

---

### P3: Comunicação Intra-VM (IPC)

**Objetivo:** Comunicação entre processos na mesma VM via memória compartilhada

**Mensagens:**
```
M = {origin, payload}
```

**Implementar:**
- `ComponentIPCChannel`: System V IPC (shmget, semget) com **ring buffer ÚNICO compartilhado**
- `SharedMemoryEngine`: Apenas loopback (NIC → NIC mesmo processo)
- **SEM POLLING**: semáforos para notificação + Observer/Observed por porta
- Latência alvo: **< 10ms**

**Identificadores:**
- `Protocol::Address = {mac, port}`
- Port: uint16_t (0-999 controle, >=1000 componentes)

**IPC Architecture:**
- **Ring buffer ÚNICO** compartilhado por todos os componentes
- **Gateway** cria IPC primeiro (initialize()), **componentes** conectam depois (attach())
- Communicator escreve → Protocol lê e faz `notify(dst_port, msg)`
- Apenas Communicator com `rank=dst_port` acorda (Observer/Observed)
- Broadcast (dst_port=0xFF) notifica TODOS os observers
- **Proteção de threads**: Observer/Observed garante que apenas porta correta acorda

---

### P4: Time-Triggered Pub/Sub

**Objetivo:** Publish-Subscribe sem publicações explícitas, baseado em períodos

**Mensagens:**
```
I = {origin, type, period}      // Interest
R = {origin, type, value}       // Response
```

**Conceito:**
- Consumer envia **INTEREST** (broadcast): "quero dados do tipo X a cada Y us"
- Producer recebe INTEREST, cria thread periódica que envia **RESPONSE**
- Se múltiplos INTERESTs do mesmo tipo chegam, calcular **MDC** dos períodos

**Implementar:**
- `Component`: Abstração de alto nível (Producer/Consumer)
- `can_produce(type, callback)`: Registra produtor
- `declare_interest(type, period, TI, TF)`: Envia interest (broadcast, 3x com 1s intervalo)
- Thread `listener`: Recebe INTERESTs, armazena em `_interests[type]`
- Thread `responder`: A cada GCD, varre `_interests`, chama callbacks, envia RESPONSEs

**Períodos (valores fixos para testes):**
- D1 = 4s
- D2 = 6s
- D3 = 8s
- D4 = 9s
- MDC: aplicado quando múltiplos interests do mesmo tipo

**TEDS (IEEE 1451):**
- Type codes para tipos de dados:
  - `0x0001`: TEMPERATURE
  - `0x0002`: PRESSURE
  - `0x0003`: SPEED
  - `0x0004`: POSITION
  - etc.

**Barreira START:**
- RSUs enviam `START` em porta de controle (10)
- Veículos aguardam `START` antes de ativar threads
- Timeout: 5s

---

### P5: Sincronização Temporal (PTP)

**Objetivo:** Sincronizar relógios das VMs usando Precision Time Protocol (IEEE 1588 simplificado)

**Mensagens:**
```
I = {origin, timestamp, type, period}
R = {origin, timestamp, type, value}
PTP = {origin, timestamp, type}  // type: SYNC, FOLLOW_UP, DELAY_REQ, DELAY_RESP
```

**Arquitetura:**
- **RSUs (VM0-VM3)**: PTP Masters (uma por quadrante)
- **Veículos**: PTP Slaves
- **Porta PTP**: 0xFE (exclusiva para PTP)

**Algoritmo Simplificado (2 mensagens consecutivas):**
```
Master (RSU)                     Slave (Veículo)
  │                                │
  │─── MSG1 (T1=now) ──────────→ │ (recebe em T2=now)
  │                                │
  │─── MSG2 (T4=now) ──────────→ │ (recebe em T3=now)
  │                                │
                                   ↓
                      Slave Protocol calcula:
                      Offset = ((T2 - T1) + (T3 - T4)) / 2
```

**IMPORTANTE:**
- Master envia **2 mensagens consecutivas** com timestamps
- **Slave Protocol** faz o cálculo do offset (não o Master!)
- T1: Master envia MSG1
- T2: Slave recebe MSG1
- T4: Master envia MSG2
- T3: Slave recebe MSG2

**Implementar:**
- `PTPMessage`: Estrutura simples com timestamp
- `Protocol::ptp_master_thread()`: Envia 2 mensagens consecutivas a cada 1s
- `Protocol::ptp_slave_thread()`: Recebe 2 mensagens, **calcula offset no Protocol do Slave**, ajusta relógio
- `Protocol::get_sync_timestamp_us()`: Retorna timestamp sincronizado
- **Critério de sincronização**: Considerar sincronizado **na primeira execução** do cálculo PTP
  - Flag `_is_synchronized` = true após primeiro offset calculado
  - Component pode checar antes de enviar INTERESTs

**Ajuste de Clock do Kernel:**
- **PREFERÍVEL**: Ajustar clock do kernel (não apenas offset em userspace)
- **SEM SUDO**: Manter offset em userspace é aceitável
  - `int64_t _clock_offset` → `get_sync_timestamp_us() = now() + _clock_offset`
- **OPCIONAL**: Usar `setcap cap_sys_time+ep ./p5` se quiser ajuste real

**Métricas:**
- Offset médio
- Jitter (variação de offset)
- Drift rate

---

### P6: Segurança e Grupos Espaciais

**Objetivo:** Comunicação segura em grupos definidos por quadrantes geográficos

**CORREÇÕES IMPORTANTES:**
1. **4 RSUs (uma por quadrante)**: VM0 (Q1), VM1 (Q2), VM2 (Q3), VM3 (Q4)
2. **RSUs são SEMPRE líderes** do grupo do seu quadrante (não há eleição)
3. **Origin simples** (NÃO codificar quadrante no origin)
4. **Quadrante é atributo separado** (NIC tem `_current_quadrant`)

**Mensagens:**
```
I = {origin, timestamp, type, period, MAC}
R = {origin, timestamp, type, value, MAC}
PTP = {origin, timestamp, type}  // PTP não tem MAC
J = {origin, timestamp, type}     // Join
K = {origin, timestamp, group_type, session_key}  // Key Distribution
```

**Conceito de Quadrantes:**
- **4 quadrantes espaciais**: NORTH (1), SOUTH (2), EAST (3), WEST (4)
- Cada **RSU** é líder fixo de seu quadrante
- **Veículos** podem migrar entre quadrantes a cada 10s
- **Filtragem espacial**: NIC droppa mensagens de outros quadrantes (exceto de RSUs)

**Fluxo de Segurança:**
1. Veículo entra em quadrante → **PRIMEIRO faz PTP** com RSU do quadrante
2. Após sincronização PTP, veículo envia **JOIN** para RSU
3. RSU (líder fixo) gera **session_key estática** para o quadrante (gerada uma vez no boot)
4. RSU envia **KEY_DISTRIBUTION** (broadcast no quadrante)
5. Veículo recebe chave, calcula MAC para todas as mensagens
6. Receptor verifica MAC; se falhar → descarta mensagem

**IMPORTANTE - Troca de Quadrante:**
- Ao trocar quadrante, veículo **DEVE**:
  1. **Repetir PTP** com nova RSU (re-sincronizar)
  2. **Enviar JOIN** ao novo grupo
  3. **Receber nova session_key** (cada quadrante tem chave diferente)
  4. **SÓ ENTÃO** pode voltar a enviar/receber INTERESTs/RESPONSEs
- Interesses antigos são **limpos** ao trocar quadrante

**MAC (Message Authentication Code):**
- Algoritmo: **XOR simples** (suficiente para o projeto)
```cpp
uint32_t generate_mac(origin, timestamp, type, payload) {
    uint32_t mac = session_key;
    mac ^= origin;
    mac ^= timestamp_lower_32;
    mac ^= timestamp_upper_32;
    mac ^= type;
    mac ^= hash(payload);  // Primeiros 4 bytes do payload
    return mac;
}
```

**Implementar:**
- `P6::MACGenerator`: Gera e verifica MACs
- `P6::GroupManager`: Gerencia membros, timeouts (10s), RSU como líder fixo
- `JoinMessage`, `KeyDistributionMessage`
- `NIC::_current_quadrant`: Atributo para quadrante atual
- Filtragem em `NIC`: Drop se `sender_quadrant != my_quadrant` (exceto RSU)
- Envelhecimento de interesses ao trocar quadrante

**Booting Sequence:**
1. **RSU0 (VM0)** inicia primeiro - **MASTER ABSOLUTA**
2. **RSU1-RSU3** iniciam e fazem **PTP como slaves** da RSU0
3. Quando todas RSUs sincronizadas (offset < 100us), geram **session_keys** estáticas para seus quadrantes
4. **Veículos iniciam**, detectam quadrante atual
5. Veículo faz **PTP com RSU do quadrante**
6. **Após PTP sync**, veículo envia **JOIN**
7. **RSU responde** com **KEY_DISTRIBUTION** (chave estática do quadrante)
8. **Agora** veículo pode enviar/receber INTERESTs/RESPONSEs

**Critérios para Comunicação:**
- ✅ **Sincronizado** (PTP com RSU)
- ✅ **Autenticado** (recebeu session_key)
- ✅ **Mesmo quadrante** (ou RSU)

---

## 4. Constantes e Valores Específicos

### 4.1. Ethernet

```cpp
const uint16_t ETHERTYPE = 0x88B5;  // Protocolo customizado
const char* INTERFACE = "eth0";      // Interface de rede
const size_t MTU = 1500;            // Maximum Transmission Unit
```

### 4.2. Protocol

```cpp
const uint16_t CONTROL_PORT = 10;      // Porta de controle (START, etc)
const uint16_t PTP_PORT = 0xFE;        // Porta exclusiva PTP
const uint16_t BROADCAST_PORT = 0xFF;  // Broadcast
const uint16_t MAX_PORT = 0xFFFF;
```

### 4.3. Shared Memory

```cpp
const size_t RING_SIZE = 32;          // Slots no ring buffer
const size_t FRAME_SIZE = 1514;       // Tamanho de frame Ethernet
```

### 4.4. Períodos (P4)

```cpp
const uint32_t D1 = 4000000;  // 4s em us
const uint32_t D2 = 6000000;  // 6s
const uint32_t D3 = 8000000;  // 8s
const uint32_t D4 = 9000000;  // 9s
```

### 4.5. Quadrantes (P6)

```cpp
const uint8_t QUADRANT_NORTH = 1;
const uint8_t QUADRANT_SOUTH = 2;
const uint8_t QUADRANT_EAST = 3;
const uint8_t QUADRANT_WEST = 4;
```

### 4.6. Timeouts

```cpp
const uint64_t MEMBER_TIMEOUT_US = 10000000;   // 10s (P6)
const uint64_t INTEREST_TIMEOUT_US = 5000000;  // 5s (P6)
const uint64_t PTP_SYNC_INTERVAL_US = 1000000; // 1s (P5)
```

---

## 5. Makefile

**Estrutura:**
```makefile
CXX = g++
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra -pthread -I.
LDFLAGS = -lrt -pthread

.DEFAULT_GOAL := p5

p1: tests/qemu/test_qemu_inter_vm.cpp $(SOURCES)
    $(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

p2: tests/engines/test_raw_socket_engine.cpp $(SOURCES)
    $(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

p3: tests/qemu/test_real_multi_process.cpp $(SOURCES)
    $(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

p4: tests/qemu/test_pubsub_inter_vm.cpp $(SOURCES)
    $(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

p5: tests/qemu/test_pubsub_inter_vm_ptp.cpp $(SOURCES)
    $(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

p6: tests/qemu/test_pubsub_groups_security.cpp $(SOURCES)
    $(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

clean:
    rm -f p1 p2 p3 p4 p5 p6 test_* *.o

collect-logs:
    mkdir -p logs
    # Wireshark: ether proto 0x88b5

.PHONY: all clean collect-logs
```

---

# PARTE II: ESPECIFICAÇÃO ARQUIVO POR ARQUIVO

## Camada 0: Utilitários e Padrões Base

### `observer.h` - Observer Pattern Base

**Responsabilidade:**
Implementar padrão Observer × Observed para notificações assíncronas com semáforos.

**Classes:**

#### `Concurrent_Observer<D, C>`

**Template Parameters:**
- `D`: Tipo dos dados observados (ex: `Buffer*`)
- `C`: Condição de observação (ex: `Protocol_Number`)

**Membros Privados:**
```cpp
Semaphore _semaphore;  // Bloqueia em p(), libera em v()
List<D> _data;         // Fila de dados recebidos
```

**Métodos Públicos:**
```cpp
Concurrent_Observer()
    // Inicializa semáforo com 0

void update(C condition, D* data)
    // Chamado pelo Observed quando evento ocorre
    // Insere data na fila
    // Faz v() no semáforo para acordar thread bloqueada

D* updated()
    // Bloqueia em p() até haver dado disponível
    // Remove e retorna dado da fila
    // ENTRADA: nenhuma
    // SAÍDA: Ponteiro para dado (bloqueia até haver dado)
```

**Interações:**
- Usado por: `NIC::Observer`, `Protocol::Observer`, `Communicator`
- Bloqueia thread até notificação chegar

---

#### `Concurrent_Observed<D, C>`

**Template Parameters:**
- `D`: Tipo dos dados observados
- `C`: Condição de observação

**Membros Privados:**
```cpp
Ordered_List<Concurrent_Observer<D, C>*, C> _observers;
```

**Métodos Públicos:**
```cpp
void attach(Concurrent_Observer<D, C>* o, C condition)
    // Adiciona observer à lista, ordenado por condition
    // ENTRADA: ponteiro para observer, condição
    // SAÍDA: void

void detach(Concurrent_Observer<D, C>* o, C condition)
    // Remove observer da lista
    // ENTRADA: ponteiro para observer, condição
    // SAÍDA: void

bool notify(C condition, D* data)
    // Notifica todos observers cuja rank() == condition
    // Chama observer->update(condition, data)
    // ENTRADA: condição, ponteiro para dados
    // SAÍDA: true se notificou alguém, false caso contrário
```

**Interações:**
- Herdado por: `NIC`, `Protocol`
- Mantém lista ordenada de observers por condição (ethertype ou port)

---

### `debug.h` - Sistema de Logging

**Responsabilidade:**
Logging condicional para debug (ativado/desativado por macro)

**Funções:**
```cpp
void Debug::log(auto... args)
    // Imprime args em stdout SE DEBUG estiver definido
    // Formato: [timestamp] args...
    // ENTRADA: argumentos variádicos
    // SAÍDA: void (imprime em stdout)
```

**Uso:**
```cpp
#define DEBUG  // Ativar logs
Debug::log("[NIC] Frame received from ", src_mac);
```

---

### `sniffer.h` - Análise de Mensagens

**Responsabilidade:**
Log detalhado de mensagens para análise (Wireshark-like)

**Funções:**
```cpp
void Sniffer::log_message(const char* context, const uint8_t* data, uint16_t size)
    // Imprime mensagem em formato hexdump
    // ENTRADA: contexto (ex: "NIC RX"), dados, tamanho
    // SAÍDA: void (imprime em stdout/arquivo)
    // Formato:
    //   [NIC RX] 14 bytes
    //   0000: FF FF FF FF FF FF 52 54 00 12 34 10 88 B5
```

---

## Camada 1: Estruturas de Mensagens

### `message.h` - Mensagem Base

**Responsabilidade:**
Envelope genérico para todas as mensagens do projeto.

**Enum MessageType:**
```cpp
enum MessageType : uint8_t {
    MSG_DATA     = 0x00,  // Mensagem genérica (P1-P2)
    MSG_INTEREST = 0x01,  // Interest (P4+)
    MSG_RESPONSE = 0x02,  // Response (P4+)
    MSG_CLOCK    = 0x03,  // PTP (P5+)
    MSG_JOIN     = 0x04,  // Join grupo (P6)
    MSG_KEY_DISTRIBUTION = 0x05,  // Distribuição chave (P6)
    MSG_SHUTDOWN = 0xFF   // Poison pill para threads
};
```

**Classe Message:**

**Membros Públicos:**
```cpp
uint8_t msg_type;                 // Tipo da mensagem
uint32_t origin;                  // ID do emissor
uint16_t size;                    // Tamanho do payload
uint8_t payload[MAX_PAYLOAD];     // Dados (max 1024 bytes)
```

**Métodos:**
```cpp
Message()
    // Construtor padrão: zera campos

Message(uint32_t origin_id, const void* data, uint16_t len)
    // ENTRADA: origin, ponteiro para dados, tamanho
    // SAÍDA: Message inicializada

void set_payload(const void* data, uint16_t len)
    // Copia dados para payload
    // ENTRADA: ponteiro para dados, tamanho
    // SAÍDA: void

uint16_t serialize(uint8_t* out) const
    // Serializa Message para buffer
    // ENTRADA: buffer de saída (deve ter >= MAX_PAYLOAD + 8 bytes)
    // SAÍDA: número de bytes escritos
    // Formato wire:
    //   [msg_type:1][origin:4][size:2][payload:size]

void deserialize(const uint8_t* in)
    // Deserializa buffer para Message
    // ENTRADA: buffer de entrada
    // SAÍDA: void (modifica this)
```

**Interações:**
- Usado por: `Communicator`, `Component`
- Wrapper para todas as mensagens específicas (Interest, Response, PTP, etc.)

---

### `interest_message.h` - Mensagem de Interesse (P4+)

**Responsabilidade:**
Solicitar dados periódicos de um tipo específico.

**Estrutura (packed):**
```cpp
struct InterestMessage {
    uint32_t seq_num;            // Número de sequência (para dedup)
    uint32_t origin;             // Quem está interessado
    uint8_t requester_mac[6];    // MAC do requester (para unicast response)
    uint64_t timestamp;          // Timestamp de criação (P5+)
    uint16_t type;               // TEDS type code
    uint32_t period;             // Período desejado (us)
    uint64_t TI;                 // Tempo de início (us desde epoch)
    uint64_t TF;                 // Tempo de fim (us desde epoch)
    uint32_t mac;                // MAC code (P6, 0 se sem segurança)
} __attribute__((packed));
```

**Métodos:**
```cpp
InterestMessage(...)
    // Construtor com todos os campos

uint16_t serialize(uint8_t* out) const
    // ENTRADA: buffer de saída
    // SAÍDA: tamanho serializado
    // Formato wire: cópia direta da struct (packed)

void deserialize(const uint8_t* in)
    // ENTRADA: buffer de entrada
    // SAÍDA: void (modifica this)
    // IMPORTANTE: Usar memcpy para evitar problemas de alinhamento

static constexpr uint16_t serialized_size()
    // SAÍDA: sizeof(InterestMessage)
```

**Fluxo:**
```
Consumer → Communicator → Protocol → NIC → Broadcast
                                            ↓
Producer ← Communicator ← Protocol ← NIC ← Recebe Interest
Producer armazena em _interests[type]
```

---

### `response_message.h` - Mensagem de Resposta (P4+)

**Responsabilidade:**
Enviar dados periódicos em resposta a um interesse.

**Estrutura (packed):**
```cpp
struct ResponseMessage {
    uint32_t seq_num;         // Número de sequência desta resposta
    uint32_t interest_seq;    // Seq_num do interest original (rastreamento)
    uint32_t origin;          // Quem está respondendo
    uint64_t timestamp;       // Timestamp de criação (P5+)
    uint16_t type;            // TEDS type code
    uint16_t value_size;      // Tamanho dos dados
    uint8_t value[MAX_VALUE_SIZE];  // Dados (max 512 bytes)
    uint32_t mac;             // MAC code (P6)
} __attribute__((packed));
```

**Métodos:**
```cpp
ResponseMessage(seq, interest_seq, origin, timestamp, type, value, value_size)
    // Construtor

uint16_t serialize(uint8_t* out) const
    // SAÍDA: tamanho serializado

void deserialize(const uint8_t* in)
    // Deserializa (usar memcpy!)

static constexpr uint16_t serialized_size()
    // SAÍDA: sizeof(struct) + value_size
```

**Fluxo:**
```
Producer (a cada period) → Communicator → Protocol → NIC → Unicast para requester_mac
                                                              ↓
Consumer ← Communicator ← Protocol ← NIC ← Recebe Response
Consumer adiciona à fila _response_queue
```

---

### `ptp_message.h` - Mensagens PTP (P5+)

**Responsabilidade:**
Sincronização temporal usando protocolo PTP simplificado (2 mensagens consecutivas).

**Estrutura (packed):**
```cpp
struct PTPMessage {
    uint32_t origin;      // Quem enviou (RSU Master)
    uint64_t timestamp;   // Timestamp de envio
    uint32_t seq_num;     // Número de sequência (1 ou 2)
} __attribute__((packed));
```

**Métodos:**
```cpp
PTPMessage(origin, timestamp, seq_num)
    // Construtor

uint16_t serialize(uint8_t* out) const
    // Serializa para buffer

void deserialize(const uint8_t* in)
    // Deserializa de buffer
```

**Algoritmo (2 mensagens consecutivas):**
```
Master (RSU)                        Slave (Veículo)
    │                                    │
    │─── MSG1 (T1=now, seq=1) ────────→ │ (recebe em T2=now)
    │                                    │
    │─── MSG2 (T4=now, seq=2) ────────→ │ (recebe em T3=now)
    │                                    │
                                         ↓
                            SLAVE PROTOCOL CALCULA:
                            Offset = ((T2-T1) + (T3-T4)) / 2
                            Ajusta clock: clock_local += offset
```

**Interações:**
- Porta exclusiva: `PTP_PORT = 0xFE`
- Master thread envia SYNC a cada 1s
- Slave thread calcula offset, ajusta clock
- `Protocol::get_sync_timestamp_us()` retorna tempo sincronizado

---

### `join_message.h` - Mensagem de Join (P6)

**Responsabilidade:**
Solicitar ingresso em grupo (quadrante).

**Estrutura (packed):**
```cpp
struct JoinMessage {
    uint32_t origin;       // Quem quer entrar
    uint64_t timestamp;    // Timestamp
    uint16_t type;         // Tipo de grupo (quadrante)
} __attribute__((packed));
```

**Fluxo:**
```
Veículo entra em quadrante
    ↓
Envia JOIN para RSU do quadrante (broadcast)
    ↓
RSU recebe, adiciona veículo ao grupo
    ↓
RSU (líder) envia KEY_DISTRIBUTION
```

---

### `key_distribution_message.h` - Distribuição de Chave (P6)

**Responsabilidade:**
RSU distribui session_key para membros do grupo.

**Estrutura (packed):**
```cpp
struct KeyDistributionMessage {
    uint32_t origin;        // RSU (líder)
    uint64_t timestamp;     // Timestamp
    uint16_t group_type;    // Quadrante
    uint32_t session_key;   // Chave de sessão (gerada por RSU)
} __attribute__((packed));
```

**Fluxo:**
```
RSU gera session_key = hash(timestamp)
    ↓
RSU envia KEY_DISTRIBUTION (broadcast no quadrante)
    ↓
Veículos recebem, armazenam session_key
    ↓
Veículos usam session_key para gerar/verificar MACs
```

---

## Camada 2: Data Link (NIC)

### `ethernet.h` - Definições Ethernet

**Responsabilidade:**
Estruturas de frame Ethernet e utilitários.

**Estruturas:**
```cpp
namespace Ethernet {

struct Address {
    std::array<uint8_t, 6> bytes;  // MAC address

    Address() : bytes({0,0,0,0,0,0}) {}
    Address(uint8_t a, uint8_t b, uint8_t c,
            uint8_t d, uint8_t e, uint8_t f)
        : bytes({a,b,c,d,e,f}) {}

    bool operator==(const Address& other) const
        // Comparação de igualdade

    bool is_broadcast() const
        // Retorna true se FF:FF:FF:FF:FF:FF

    static Address broadcast()
        // Retorna {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}
};

struct FrameHeader {
    Address destination;   // MAC destino
    Address source;        // MAC origem
    uint16_t ethertype;    // 0x88B5
} __attribute__((packed));

struct Frame {
    FrameHeader header;
    uint8_t payload[MTU];  // Max 1500 bytes
} __attribute__((packed));

typedef uint16_t Protocol_Number;  // Ethertype

const Protocol_Number PROTO = 0x88B5;

} // namespace Ethernet
```

**Constantes:**
```cpp
const size_t MTU = 1500;
const size_t FRAME_HEADER_SIZE = 14;  // 6 + 6 + 2
const size_t MAX_PAYLOAD = MTU - FRAME_HEADER_SIZE;
```

---

### `nic.h` - Network Interface Card

**Responsabilidade:**
Abstração da camada de enlace. Envia/recebe frames Ethernet. Notifica observers por `ethertype`.

**Template:**
```cpp
template <typename Engine>
class NIC : public Ethernet,
            public Conditional_Data_Observed<Buffer*, Ethernet::Protocol_Number>,
            private Engine
```

**Engine pode ser:**
- `RawSocketEngine`: Inter-VM (AF_PACKET)
- `SharedMemoryEngine`: Intra-VM (shmget)

**Membros Privados:**
```cpp
Address _address;           // MAC deste NIC
Statistics _statistics;     // Pacotes enviados/recebidos
Buffer _buffer[BUFFER_SIZE]; // Pool de buffers
std::thread _rx_thread;     // Thread de recepção
std::atomic<bool> _running; // Flag de controle
uint8_t _current_quadrant;  // P6: Quadrante atual (1-4)
```

**Métodos Públicos:**

```cpp
NIC(const Address& mac)
    // Inicializa NIC com MAC address
    // Inicia thread de recepção
    // ENTRADA: MAC address
    // SAÍDA: NIC inicializado

~NIC()
    // Para thread de recepção
    // Libera recursos

int send(Address dst, Protocol_Number prot, const void* data, unsigned int size)
    // Envia frame Ethernet
    // ENTRADA: MAC destino, ethertype, dados, tamanho
    // SAÍDA: bytes enviados ou -1 em erro
    // Fluxo:
    //   1. Cria FrameHeader {dst, _address, prot}
    //   2. Copia dados para frame.payload
    //   3. Chama Engine::send()

Buffer* alloc(Address dst, Protocol_Number prot, unsigned int size)
    // Aloca buffer do pool
    // ENTRADA: destino, ethertype, tamanho
    // SAÍDA: Ponteiro para buffer ou nullptr (se pool esgotado)
    // **Se pool vazio**: Retorna nullptr → Caller DROPA pacote (como mundo real)
    // **Estatísticas**: Incrementa _statistics.dropped

int send(Buffer* buf)
    // Envia buffer pré-alocado
    // ENTRADA: ponteiro para buffer
    // SAÍDA: bytes enviados

void free(Buffer* buf)
    // Libera buffer de volta ao pool

int receive(Buffer* buf, Address* src, Address* dst, void* data, unsigned int size)
    // Extrai dados de buffer recebido
    // ENTRADA: buffer, ponteiros para src/dst, buffer de saída, tamanho
    // SAÍDA: bytes copiados
    // Fluxo:
    //   1. Extrai header: src = frame.header.source
    //   2. Copia frame.payload para data
    //   3. Retorna tamanho do payload

const Address& address() const
    // SAÍDA: MAC address deste NIC

void address(Address address)
    // Define MAC address
    // ENTRADA: novo MAC

void attach(Observer* obs, Protocol_Number prot)
    // Anexa observer para ethertype
    // ENTRADA: ponteiro para observer, ethertype
    // SAÍDA: void
    // Herda de Observed::attach()

void detach(Observer* obs, Protocol_Number prot)
    // Remove observer

uint8_t get_quadrant() const
    // P6: Retorna quadrante atual

void set_quadrant(uint8_t quadrant)
    // P6: Define quadrante
    // Filtragem em receive_thread:
    //   Se sender_quadrant != my_quadrant E sender não é RSU → DROP
```

**Thread de Recepção:**
```cpp
void receive_thread()
    // Loop infinito:
    // 1. Bloqueia em Engine::receive() (recv() ou semáforo)
    // 2. Frame chega → extrai ethertype
    // 3. P6: Filtra por quadrante
    //    Se sender_quadrant != _current_quadrant E sender não é RSU:
    //        free(buf); continue;
    // 4. notify(ethertype, buf) → acorda observers
    // 5. Se ninguém consumiu buf → free(buf)
```

**Interações:**
- **Entrada**: `Protocol::attach(this, PROTO)` → NIC sabe notificar Protocol
- **Saída**: Quando frame chega → `notify(ethertype, buf)` → Protocol::update()

---

## Camada 2.5: Engines (Abstração Física)

### `engine.h` - Interface Base

**Responsabilidade:**
Interface abstrata para diferentes meios físicos.

**Classe:**
```cpp
class Engine {
public:
    virtual int send(const void* data, unsigned int size) = 0;
        // ENTRADA: dados, tamanho
        // SAÍDA: bytes enviados ou -1

    virtual int receive(void* data, unsigned int size) = 0;
        // ENTRADA: buffer, tamanho
        // SAÍDA: bytes recebidos (bloqueia até receber)

    virtual ~Engine() = default;
};
```

---

### `raw_socket_engine.h` - Engine para Inter-VM

**Responsabilidade:**
Comunicação inter-VM via raw sockets AF_PACKET.

**Membros Privados:**
```cpp
int _sockfd;                // Socket file descriptor
std::string _interface;     // Nome da interface ("eth0")
sockaddr_ll _socket_addr;   // Endereço do socket
```

**Métodos:**

```cpp
RawSocketEngine(const std::string& interface = "eth0")
    // Cria socket AF_PACKET, SOCK_RAW
    // Vincula à interface
    // ENTRADA: nome da interface
    // SAÍDA: Engine inicializado
    // Passos:
    //   1. socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL))
    //   2. ioctl(SIOCGIFINDEX) para obter ifindex
    //   3. bind() socket à interface

~RawSocketEngine()
    // Fecha socket

int send(const void* data, unsigned int size) override
    // Envia frame via sendto()
    // ENTRADA: dados (frame Ethernet completo), tamanho
    // SAÍDA: bytes enviados
    // IMPORTANTE: data já contém FrameHeader + payload

int receive(void* data, unsigned int size) override
    // Recebe frame via recvfrom() (BLOQUEIA)
    // ENTRADA: buffer, tamanho max
    // SAÍDA: bytes recebidos
    // IMPORTANTE: Retorna frame completo (header + payload)
```

**Interações:**
- Usado por `NIC<RawSocketEngine>`
- Comunica com `eth0` da VM

---

### `shared_memory_engine.h` - Engine para Loopback

**Responsabilidade:**
**APENAS LOOPBACK**: Permite NIC enviar frames para si mesmo (NIC → NIC no mesmo processo).
**NÃO FAZ IPC ENTRE PROCESSOS!** Para IPC real, ver `ComponentIPCChannel`.

**Membros Privados:**
```cpp
std::queue<LoopbackFrame> _loopback_queue;  // Fila de frames loopback
std::mutex _mutex;                          // Proteção da fila
std::condition_variable _cv;                // Notificação
```

**Estruturas:**
```cpp
struct LoopbackFrame {
    uint8_t data[FRAME_SIZE];
    uint16_t size;
};
```

**Métodos:**

```cpp
SharedMemoryEngine()
    // Inicializa fila de loopback
    // ENTRADA: nenhuma
    // SAÍDA: Engine pronto para loopback

int send(const void* data, unsigned int size) override
    // Envia frame para si mesmo (loopback)
    // ENTRADA: dados (frame completo), tamanho
    // SAÍDA: bytes escritos
    // Passos:
    //   1. std::lock_guard lock(_mutex)
    //   2. Copia frame para fila: _loopback_queue.push({data, size})
    //   3. _cv.notify_one()  // Acorda thread de recepção
    //   4. return size

int receive(void* data, unsigned int size) override
    // Recebe frame de loopback (BLOQUEIA até haver frame)
    // ENTRADA: buffer, tamanho max
    // SAÍDA: bytes lidos
    // Passos:
    //   1. std::unique_lock lock(_mutex)
    //   2. _cv.wait(lock, [queue não vazia])  // Bloqueia até haver frame
    //   3. frame = _loopback_queue.front()
    //   4. _loopback_queue.pop()
    //   5. memcpy(data, frame.data, frame.size)
    //   6. return frame.size
```

**Uso:**
```cpp
// NIC<SharedMemoryEngine> envia para si mesmo
nic.send(my_mac, PROTO, data, size);
// → SharedMemoryEngine coloca na fila
// → Thread RX do NIC recebe via receive()
// → NIC notifica Protocol
```

**IMPORTANTE:**
- **NÃO É IPC!** Apenas loopback (mesmo processo)
- Para IPC real entre processos: usar `ComponentIPCChannel`

---

### `engines.h` - Factory de Engines

**Responsabilidade:**
Criar engine apropriado (Raw ou Shared Memory) baseado em configuração.

**Funções:**
```cpp
Engine* create_engine(EngineType type, const std::string& config)
    // ENTRADA: tipo (RAW_SOCKET ou SHARED_MEMORY), config (interface ou port)
    // SAÍDA: Ponteiro para engine criado
    // Exemplo:
    //   create_engine(RAW_SOCKET, "eth0") → new RawSocketEngine("eth0")
    //   create_engine(SHARED_MEMORY, "10") → new SharedMemoryEngine(10)
```

---

## Camada 2.6: IPC Infrastructure (Communicator ↔ Protocol Gateway)

### `component_ipc_channel.h` - Canal IPC Real

**Responsabilidade:**
IPC real entre **processos componentes** (Communicators) e **processo gateway** (Protocol).
System V IPC (shmget/semget) com **ring buffer ÚNICO compartilhado**.
**SEM POLLING** - Observer/Observed com semáforos, notify por porta.

**IMPORTANTE:**
- **Este é o IPC REAL** entre Communicators e Protocol
- **NÃO confundir** com SharedMemoryEngine (que é apenas loopback NIC→NIC)
- **Ring buffer ÚNICO** compartilhado por TODOS os componentes
- Protocol faz `notify(port, msg)` → apenas Communicator com aquela porta acorda
- Broadcast: mensagens com dst_port=0xFF notificam TODOS os observers

**Membros Privados:**
```cpp
static int _shmid;              // Shared memory ID (único, compartilhado)
static int _semid;              // Semaphore set ID (único)
static RingRegion* _region;     // Ponteiro para memória compartilhada (único)
static bool _initialized;       // Flag de inicialização
```

**Estruturas:**
```cpp
struct RingHeader {
    uint32_t head;  // Índice do produtor (protegido por semáforo)
    uint32_t tail;  // Índice do consumidor (protegido por semáforo)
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
    RingSlot slots[RING_SIZE];  // 64 slots (maior para múltiplos componentes)
} __attribute__((packed));
```

**Métodos:**

```cpp
static void initialize()
    // Cria/abre memória compartilhada ÚNICA (chamado por Gateway)
    // ENTRADA: nenhuma
    // SAÍDA: Ring buffer criado
    // Passos:
    //   1. key = ftok("/tmp/automotive_ipc", 'G')  // 'G' = Gateway
    //   2. _shmid = shmget(key, sizeof(RingRegion), IPC_CREAT | 0666)
    //   3. _region = shmat(_shmid, NULL, 0)
    //   4. _semid = semget(key+0x10000, 3, IPC_CREAT | 0666)
    //      Semáforos: [0]=mutex, [1]=items_available, [2]=slots_available
    //   5. Inicializa semáforos: semctl(SETVAL, 1)
    //   6. _initialized = true

static void attach()
    // Componente se anexa ao ring existente (chamado por Communicator)
    // ENTRADA: nenhuma
    // SAÍDA: Anexado ao ring
    // Passos:
    //   1. key = ftok("/tmp/automotive_ipc", 'G')
    //   2. _shmid = shmget(key, sizeof(RingRegion), 0666)  // NÃO cria
    //   3. _region = shmat(_shmid, NULL, 0)
    //   4. _semid = semget(key+0x10000, 3, 0666)

~ComponentIPCChannel()
    // Desanexa memória: shmdt(_region)

int write(uint16_t src_port, uint16_t dst_port, const void* data, uint16_t size)
    // Escreve mensagem no ring (usado por Communicator e Protocol)
    // ENTRADA: porta origem, porta destino, dados, tamanho
    // SAÍDA: bytes escritos ou -1
    // Passos:
    //   1. sem_wait(_semid, 2)  // Espera slot disponível
    //   2. sem_wait(_semid, 0)  // Lock mutex
    //   3. head = _region->header.head
    //   4. slot = _region->slots[head]
    //   5. slot.src_port = src_port
    //   6. slot.dst_port = dst_port
    //   7. slot.payload_size = size
    //   8. memcpy(slot.payload, data, size)
    //   9. slot.busy = 1
    //  10. _region->header.head = (head + 1) % RING_SIZE
    //  11. sem_post(_semid, 0)  // Unlock mutex
    //  12. sem_post(_semid, 1)  // Sinaliza item disponível → ACORDA LEITORES!
    //  13. return size

int read(uint16_t* src_port, uint16_t* dst_port, void* data, uint16_t max_size)
    // Lê mensagem do ring (usado por Protocol)
    // BLOQUEIA até haver mensagem
    // ENTRADA: ponteiros para src/dst ports (saída), buffer, tamanho max
    // SAÍDA: bytes lidos
    // Passos:
    //   1. sem_wait(_semid, 1)  // BLOQUEIA até haver item → SEM POLLING!
    //   2. sem_wait(_semid, 0)  // Lock mutex
    //   3. tail = _region->header.tail
    //   4. slot = _region->slots[tail]
    //   5. *src_port = slot.src_port
    //   6. *dst_port = slot.dst_port
    //   7. bytes = min(max_size, slot.payload_size)
    //   8. memcpy(data, slot.payload, bytes)
    //   9. slot.busy = 0
    //  10. _region->header.tail = (tail + 1) % RING_SIZE
    //  11. sem_post(_semid, 0)  // Unlock mutex
    //  12. sem_post(_semid, 2)  // Sinaliza slot disponível
    //  13. return bytes
```

**Proteção de Threads via Observer/Observed:**
```cpp
// Protocol lê ring → notify(dst_port, msg) → apenas observer com rank=dst_port acorda

void protocol_ipc_receiver_thread() {
    while (running) {
        uint16_t src_port, dst_port;
        uint8_t buffer[MTU];

        // Bloqueia até mensagem chegar
        int bytes = ComponentIPCChannel::read(&src_port, &dst_port, buffer, MTU);

        if (bytes > 0) {
            // Processa mensagem
            if (dst_port == 0xFF) {
                // Broadcast: notifica TODOS os observers
                _observed.notify_all(buffer);
            } else {
                // Unicast: notifica apenas observer com rank=dst_port
                _observed.notify(dst_port, buffer);  // Apenas aquele Communicator acorda!
            }
        }
    }
}
```

**Integração com Communicator:**
```cpp
// Communicator se registra como observer da sua porta
class Communicator : public Concurrent_Observer<Buffer*, uint16_t> {
    Communicator(Protocol& protocol, uint16_t my_port) {
        ComponentIPCChannel::attach();  // Anexa ao ring
        protocol.attach(this, my_port); // Registra observer para minha porta
    }

    void send(Message* msg) {
        ComponentIPCChannel::write(my_port, dst_port, msg, size);
    }

    void receive(Message* msg) {
        Buffer* buf = this->updated();  // Bloqueia até notify() acordar
        // Deserializa msg de buf
    }
};
```

**Fluxo Completo:**

**Envio (Componente → Rede):**
```
1. Communicator.send(msg)
2. → ComponentIPCChannel.write(src_port, dst_port, msg)
3. → Escreve em ring ÚNICO, faz sem_post(items_available)
4. → Protocol thread acorda (sem_wait retorna)
5. → Protocol.read() extrai mensagem
6. → Protocol.send_impl() envia via NIC
7. → RawSocketEngine → eth0
```

**Recepção (Rede → Componente):**
```
1. RawSocketEngine.receive() ← eth0
2. → NIC.notify(ethertype, frame)
3. → Protocol.update(frame)
4. → Protocol extrai dst_port do frame
5. → ComponentIPCChannel.write(protocol_port, dst_port, frame)
6. → Protocol IPC thread lê: read() → extrai dst_port
7. → Protocol.notify(dst_port, frame)  // Observer/Observed
8. → Apenas Communicator com rank=dst_port acorda!
9. → Communicator.updated() retorna frame
10. → Component.receive(msg)
```

---

## Camada 3: Network (Protocol)

### `protocol.h` - Camada de Rede

**Responsabilidade:**
Roteamento, multiplexação por porta, PTP, segurança (P6).

**Template:**
```cpp
template <typename NIC>
class Protocol : private typename NIC::Observer
```

**Membros Privados:**
```cpp
NIC& _nic;                          // Referência para NIC
static Observed _observed;          // Singleton para notificar Communicators
std::map<uint32_t, PTPState> _ptp_states;  // Estados PTP de neighbors
std::atomic<int64_t> _clock_offset; // Offset de relógio (us)
std::thread _ptp_master_thread;     // Thread de master PTP
std::thread _ptp_slave_thread;      // Thread de slave PTP
P6::GroupManager _group_manager;    // P6: Gerenciador de grupos
uint32_t _session_key;              // P6: Chave de sessão
```

**Nested Classes:**

#### `Protocol::Address`

```cpp
class Address {
public:
    Physical_Address paddr;  // MAC address
    uint16_t port;           // Porta virtual

    Address() : port(0) {}
    Address(Physical_Address pa, uint16_t p) : paddr(pa), port(p) {}

    bool operator==(const Address& other) const
        // Comparação: paddr == other.paddr && port == other.port

    static Address broadcast()
        // Retorna {FF:FF:FF:FF:FF:FF, 0xFF}
};
```

#### `Protocol::Header`

```cpp
class Header {
public:
    uint16_t src_port;   // Porta origem
    uint16_t dst_port;   // Porta destino
    uint16_t size;       // Tamanho do payload
    uint16_t checksum;   // Checksum simples (opcional)
} __attribute__((packed));
```

**Métodos Públicos:**

```cpp
Protocol(NIC& nic)
    // Anexa-se como observer do NIC para PROTO (0x88B5)
    // ENTRADA: Referência para NIC
    // SAÍDA: Protocol inicializado
    // Passos:
    //   1. _nic = nic
    //   2. _nic.attach(this, PROTO)
    //   3. Inicia threads PTP se for master ou slave

~Protocol()
    // Desanexa-se do NIC
    // Para threads PTP

int send_impl(Address from, Address to, const void* data, unsigned int size)
    // Envia pacote via NIC
    // ENTRADA: endereço origem, destino, dados, tamanho
    // SAÍDA: bytes enviados
    // Fluxo:
    //   1. Cria Header {from.port, to.port, size, checksum}
    //   2. Buffer = alloc_buffer()
    //   3. Copia header + data para buffer
    //   4. _nic.send(to.paddr, PROTO, buffer, header_size + size)
    //   5. P6: Se mensagem de dados, calcular MAC e incluir

int receive_impl(Buffer* buf, Address* from, void* data, unsigned int size)
    // Extrai payload de buffer
    // ENTRADA: buffer recebido, ponteiro para from, buffer de saída, tamanho
    // SAÍDA: bytes copiados
    // Fluxo:
    //   1. Extrai Header de buf
    //   2. from->paddr = buf->header.source
    //   3. from->port = header.src_port
    //   4. memcpy(data, buf->payload + sizeof(Header), header.size)
    //   5. P6: Verificar MAC se mensagem tiver
    //   6. _nic.free(buf)

void attach(Observer* obs, uint16_t port)
    // Anexa observer para porta específica
    // ENTRADA: ponteiro para observer, porta
    // SAÍDA: void
    // _observed.attach(obs, port)

void detach(Observer* obs, uint16_t port)
    // Remove observer

uint64_t get_sync_timestamp_us() const
    // P5: Retorna timestamp sincronizado via PTP
    // SAÍDA: timestamp em us desde epoch
    // Cálculo:
    //   local_time = chrono::now()
    //   return local_time + _clock_offset
```

**Thread PTP Master:**
```cpp
void ptp_master_thread()
    // Loop (a cada 1s):
    // 1. T1 = get_timestamp_us()
    // 2. Envia MSG1 {origin, T1, seq=1} (broadcast)
    // 3. T4 = get_timestamp_us()
    // 4. Envia MSG2 {origin, T4, seq=2} (broadcast, imediatamente após MSG1)
    // 5. Sleep(1s)
```

**Thread PTP Slave:**
```cpp
void ptp_slave_thread()
    // Loop:
    // 1. Recebe MSG1 {T1, seq=1}
    // 2. T2 = get_timestamp_us()  // Momento de recepção
    // 3. Recebe MSG2 {T4, seq=2}
    // 4. T3 = get_timestamp_us()  // Momento de recepção
    // 5. **CALCULA OFFSET** (feito no Protocol do Slave!):
    //    offset = ((T2 - T1) + (T3 - T4)) / 2
    // 6. _clock_offset.store(offset)
    // 7. Ajusta clock do kernel (clock_adjtime ou similar)
```

**P6 - Segurança:**
```cpp
uint32_t generate_mac(const Message& msg)
    // Gera MAC usando XOR
    // ENTRADA: Mensagem
    // SAÍDA: MAC code
    // Algoritmo:
    //   mac = _session_key
    //   mac ^= msg.origin
    //   mac ^= msg.timestamp (lower 32)
    //   mac ^= msg.timestamp (upper 32)
    //   mac ^= msg.type
    //   mac ^= hash(msg.payload)  // Primeiros 4 bytes
    //   return mac

bool verify_mac(const Message& msg, uint32_t received_mac)
    // Verifica MAC
    // ENTRADA: Mensagem, MAC recebido
    // SAÍDA: true se válido
    // return (received_mac == generate_mac(msg))
```

**Callback do Observer (NIC):**
```cpp
void update(typename NIC::Observed* obs, NIC::Protocol_Number prot, Buffer* buf) override
    // Chamado quando NIC recebe frame com ethertype=PROTO
    // ENTRADA: observed (NIC), protocol number, buffer
    // SAÍDA: void
    // Fluxo:
    //   1. Extrai Header de buf
    //   2. dst_port = header.dst_port
    //   3. Se dst_port == PTP_PORT:
    //         Processa PTP (envia para thread PTP)
    //   4. Senão:
    //         notify(dst_port, buf)  // Acorda Communicators
    //   5. Se ninguém consumiu buf: _nic.free(buf)
```

**Interações:**
- **Observado por**: `Communicator` (observers por porta)
- **Observador de**: `NIC` (observer de ethertype 0x88B5)
- **Notifica**: Quando frame com porta X chega → `notify(X, buf)` → `Communicator::update()`

---

## Camada 4: Transport/Session (Communicator)

### `communicator.h` - Endpoint de Comunicação

**Responsabilidade:**
API de alto nível para envio/recepção de mensagens. Bloqueia em receive até mensagem chegar.

**Template:**
```cpp
template <typename Channel>
class Communicator : public Concurrent_Observer<typename Channel::Buffer, uint16_t>
```

**Channel geralmente é `Protocol<NIC<Engine>>`**

**Membros Privados:**
```cpp
Channel& _channel;       // Referência para Protocol
Address _address;        // Endereço deste communicator {mac, port}
```

**Métodos Públicos:**

```cpp
Communicator(Channel& channel, Address address)
    // Anexa-se ao canal na porta especificada
    // ENTRADA: Referência para canal, endereço
    // SAÍDA: Communicator inicializado
    // Passos:
    //   1. _channel = channel
    //   2. _address = address
    //   3. _channel.attach(this, address.port)

~Communicator()
    // Desanexa-se do canal
    // _channel.detach(this, _address.port)

bool send(const Message* message)
    // Envia mensagem via canal
    // ENTRADA: Ponteiro para mensagem
    // SAÍDA: true se enviou com sucesso
    // Fluxo:
    //   1. Serializa message → buffer
    //   2. _channel.send_impl(_address, Address::broadcast(), buffer, size)
    //   3. return (bytes_sent > 0)

bool receive(Message* message)
    // Recebe mensagem (BLOQUEIA até chegar)
    // ENTRADA: Ponteiro para mensagem (saída)
    // SAÍDA: true se recebeu
    // Fluxo:
    //   1. Buffer* buf = Observer::updated()  // BLOQUEIA em semáforo
    //   2. Address from;
    //   3. _channel.receive_impl(buf, &from, buffer, size)
    //   4. message->deserialize(buffer)
    //   5. return true
```

**Callback do Observer (Protocol):**
```cpp
void update(typename Channel::Observed* obs, uint16_t port, Buffer* buf) override
    // Chamado quando Protocol recebe mensagem para esta porta
    // ENTRADA: observed (Protocol), porta, buffer
    // SAÍDA: void
    // Fluxo:
    //   1. Observer::update(port, buf)  // Insere buf na fila, faz v() no semáforo
    //   2. Thread bloqueada em receive() acorda
```

**Interações:**
- **Usado por**: `Component`
- **Observador de**: `Protocol` (porta específica)
- **Bloqueia em**: `receive()` até `Protocol::notify()` acordar via semáforo

---

## Camada 5: Application (Component)

### `component.h` - Abstração Pub/Sub

**Responsabilidade:**
Time-Triggered Publish-Subscribe. Producers/Consumers de alto nível.

**Template:**
```cpp
template <typename Channel>
class Component
```

**Membros Privados:**
```cpp
Channel& _channel;                          // Referência para Protocol
Address _address;                           // Endereço deste componente
uint32_t _origin;                           // ID único
std::atomic<uint32_t> _next_interest_seq;   // Seq para interests
std::atomic<uint32_t> _next_response_seq;   // Seq para responses

// Produtores
std::map<uint16_t, ProducerCallback> _producers;  // type → callback
std::mutex _producers_mutex;

// Interesses recebidos
struct Interest {
    uint32_t seq_num;
    uint32_t requester;
    uint8_t requester_mac[6];
    uint32_t period;
    uint64_t TI, TF;
    uint64_t last_sent;
};
std::map<uint16_t, std::vector<Interest>> _interests;  // type → interesses
std::mutex _interests_mutex;

// Fila de responses recebidas
struct SerializedResponse {
    uint8_t buffer[ResponseMessage::MAX_VALUE_SIZE + 100];
    uint16_t size;
};
std::queue<SerializedResponse> _response_queue;
std::mutex _response_queue_mutex;
std::condition_variable _response_cv;

// Threads
std::thread _listener_thread;
std::thread _responder_thread;
std::atomic<bool> _running;
std::atomic<uint32_t> _gcd_period;  // GCD dos períodos de interesse
```

**Typedef:**
```cpp
typedef std::function<void(uint8_t* value_out, uint16_t& size_out)> ProducerCallback;
```

**Métodos Públicos:**

```cpp
Component(Channel& channel, Address address, uint32_t origin)
    // Inicializa component, inicia threads
    // ENTRADA: Referência para canal, endereço, ID único
    // SAÍDA: Component inicializado
    // Passos:
    //   1. Inicializa membros
    //   2. Inicia _listener_thread
    //   3. Inicia _responder_thread

~Component()
    // Para threads, envia shutdown message

void can_produce(uint16_t type, ProducerCallback producer)
    // Registra que este component pode produzir dados do tipo
    // ENTRADA: TEDS type code, callback de produção
    // SAÍDA: void
    // Armazena em _producers[type] = producer

void declare_interest(uint16_t type, uint32_t period_us, uint64_t TI, uint64_t TF)
    // Declara interesse em receber dados do tipo
    // ENTRADA: tipo, período (us), tempo início, tempo fim
    // SAÍDA: void (assíncrono, thread temporária envia interests)
    // Fluxo:
    //   1. Cria thread temporária (detached)
    //   2. Thread: for (i=0; i<3; i++):
    //        - seq = _next_interest_seq++
    //        - timestamp = _channel.get_sync_timestamp_us()
    //        - msg = InterestMessage(seq, origin, mac, timestamp, type, period, TI, TF)
    //        - Serializa e envia via broadcast
    //        - sleep(1s)

bool receive_response(ResponseMessage* response)
    // Recebe response da fila (BLOQUEIA até chegar)
    // ENTRADA: Ponteiro para response (saída)
    // SAÍDA: true se recebeu, false se component está parando
    // Fluxo:
    //   1. std::unique_lock lock(_response_queue_mutex)
    //   2. _response_cv.wait(lock, [queue não vazia ou !_running])
    //   3. Se !_running: return false
    //   4. ser_resp = _response_queue.front(); _response_queue.pop()
    //   5. response->deserialize(ser_resp.buffer)
    //   6. return true
```

**Thread Listener:**
```cpp
void listener_thread()
    // Loop infinito:
    // 1. Recebe mensagem via _channel.receive_impl()
    // 2. Deserializa Message
    // 3. Switch (msg.msg_type):
    //    MSG_SHUTDOWN:
    //        break;  // Sai do loop
    //    MSG_INTEREST:
    //        - Deserializa InterestMessage
    //        - Se produzimos este tipo:
    //            * Verifica duplicata (origin + seq_num)
    //            * Se novo: adiciona a _interests[type]
    //            * recalculate_gcd()
    //    MSG_RESPONSE:
    //        - Serializa e adiciona a _response_queue
    //        - _response_cv.notify_one()
    //    MSG_JOIN (P6):
    //        - Processa ingresso em grupo
    //    MSG_KEY_DISTRIBUTION (P6):
    //        - Armazena session_key
```

**Thread Responder:**
```cpp
void periodic_responder_thread()
    // Loop (a cada GCD):
    // 1. sleep(_gcd_period)
    // 2. now = _channel.get_sync_timestamp_us()
    // 3. Para cada tipo em _producers:
    //      Para cada interest em _interests[tipo]:
    //        Se now >= interest.TI E now <= interest.TF:
    //          Se (now - interest.last_sent) >= interest.period:
    //            - Chama callback → gera value
    //            - seq = _next_response_seq++
    //            - msg = ResponseMessage(seq, interest.seq_num, origin, now, tipo, value, value_size)
    //            - Envia UNICAST para interest.requester_mac
    //            - interest.last_sent = now
```

**Funções Auxiliares:**
```cpp
void recalculate_gcd()
    // Recalcula GCD de todos os períodos em _interests
    // SAÍDA: void (atualiza _gcd_period)
    // Algoritmo:
    //   periods = []
    //   Para cada tipo em _interests:
    //     Para cada interest:
    //       periods.push(interest.period)
    //   _gcd_period = gcd(periods)  // Algoritmo de Euclides

uint32_t gcd(uint32_t a, uint32_t b)
    // Algoritmo de Euclides
    // ENTRADA: dois números
    // SAÍDA: GCD
    // return (b == 0) ? a : gcd(b, a % b)

void send_shutdown_message()
    // Envia MSG_SHUTDOWN para si mesmo (acordar listener thread)
    // SAÍDA: void
    // msg.msg_type = MSG_SHUTDOWN
    // _channel.send_impl(_address, _address, msg)
```

**Interações:**
- **Usa**: `Communicator` (via `Channel` = `Protocol`)
- **Envia**: INTERESTs (broadcast), RESPONSEs (unicast)
- **Recebe**: INTERESTs de consumers, RESPONSEs de producers

---

## Camada 6: Segurança (P6)

### `p6_security.h` - MAC e Grupos

**Namespace P6**

#### `P6::MACGenerator`

**Responsabilidade:**
Gerar e verificar Message Authentication Codes.

**Membros:**
```cpp
uint32_t _session_key;  // Chave de sessão (distribuída por RSU)
```

**Métodos:**
```cpp
void set_session_key(uint32_t key)
    // Define chave de sessão
    // ENTRADA: chave (gerada por RSU)

uint32_t generate_interest_mac(origin, timestamp, type, period) const
    // Gera MAC para interest
    // ENTRADA: campos do interest
    // SAÍDA: MAC code (32 bits)
    // Algoritmo XOR:
    //   mac = _session_key
    //   mac ^= origin
    //   mac ^= (timestamp & 0xFFFFFFFF)
    //   mac ^= (timestamp >> 32)
    //   mac ^= type
    //   mac ^= period
    //   return mac

uint32_t generate_response_mac(origin, timestamp, type, value, value_size) const
    // Gera MAC para response
    // Similar ao interest, mas inclui hash(value)

bool verify_interest_mac(received_mac, origin, timestamp, type, period) const
    // Verifica MAC de interest
    // ENTRADA: MAC recebido, campos
    // SAÍDA: true se válido
    // return (received_mac == generate_interest_mac(...))

bool verify_response_mac(received_mac, origin, timestamp, type, value, value_size) const
    // Verifica MAC de response
```

---

#### `P6::GroupManager`

**Responsabilidade:**
Gerenciar grupos (quadrantes), membros, timeouts. **RSUs são líderes fixos**.

**Estruturas:**
```cpp
struct GroupMember {
    uint32_t origin;
    uint64_t last_seen;
    bool is_leader;  // Sempre true para RSUs
};
```

**Membros:**
```cpp
std::map<uint16_t, std::vector<GroupMember>> _groups;  // group_type → members
std::mutex _mutex;
uint32_t _my_origin;
bool _is_rsu;  // NOVO: Flag se sou RSU
```

**Métodos:**
```cpp
GroupManager(uint32_t my_origin, bool is_rsu)
    // Inicializa gerenciador
    // ENTRADA: meu ID, flag se sou RSU
    // SAÍDA: GroupManager inicializado

void add_member(uint16_t group_type, uint32_t origin, uint64_t timestamp)
    // Adiciona membro ao grupo
    // ENTRADA: tipo de grupo (quadrante), origin do membro, timestamp
    // SAÍDA: void
    // Passos:
    //   1. Verifica se já existe
    //   2. Se existe: atualiza last_seen
    //   3. Se novo: adiciona à lista
    //   4. Se origin é RSU: marca is_leader = true

void cleanup_inactive_members(uint64_t current_time)
    // Remove membros inativos (timeout 10s)
    // ENTRADA: timestamp atual
    // SAÍDA: void
    // Para cada grupo:
    //   Remove membros com (current_time - last_seen) > 10s
    //   EXCETO RSUs (nunca remove RSUs)

bool am_i_leader(uint16_t group_type) const
    // Verifica se sou líder
    // ENTRADA: tipo de grupo
    // SAÍDA: true se sou líder
    // return _is_rsu

uint32_t get_leader(uint16_t group_type) const
    // Obtém origin do líder
    // ENTRADA: tipo de grupo
    // SAÍDA: origin do líder (RSU)
    // Para cada membro:
    //   Se member.is_leader: return member.origin
```

**IMPORTANTE:**
- **RSUs são SEMPRE líderes** (não há eleição)
- Cada quadrante tem 1 RSU que é o líder fixo
- Veículos NUNCA se tornam líderes

---

# PARTE III: TESTES E VALIDAÇÃO

## Estrutura de Testes

### Unit Tests (tests/*)

**NIC Tests:**
- `test_nic_send.cpp`: Envia frames simples
- `test_nic_receive.cpp`: Recebe e valida frames

**Protocol Tests:**
- `test_protocol_send.cpp`: Envia pacotes com porta
- `test_protocol_receive.cpp`: Recebe e filtra por porta
- `test_multi_process.cpp`: Múltiplos processos, IPC

**Communicator Tests:**
- `test_communicator_send.cpp`: Envia Messages
- `test_communicator_receive.cpp`: Recebe Messages bloqueante

**Engine Tests:**
- `test_raw_socket_engine.cpp`: Raw socket inter-VM
- `test_shared_memory_engine.cpp`: IPC intra-VM

---

### Integration Tests (tests/qemu/*)

**P1: `test_qemu_inter_vm.cpp`**
- 5 VMs, raw sockets
- Envio/recepção broadcast
- Validar latência < 1ms

**P2: `test_real_multi_process.cpp`**
- Processos intra-VM
- Shared memory IPC
- Validar latência < 10ms
- **SEM POLLING**: Observer/Observed

**P3: `test_component_simple.cpp`**
- Component simples (producer/consumer)
- IPC via SharedMemoryEngine

**P4: `test_pubsub_inter_vm.cpp`**
- Inter-VM pub/sub
- INTERESTs broadcast, RESPONSEs unicast
- Verificar GCD, períodos D1-D4

**P5: `test_pubsub_inter_vm_ptp.cpp`**
- PTP entre RSUs e veículos
- Offset < 1ms
- Jitter < 100us
- Validar timestamps sincronizados

**P6: `test_pubsub_groups_security.cpp`**
- 4 RSUs (uma por quadrante)
- Veículos trocam quadrante a cada 10s
- JOIN, KEY_DISTRIBUTION
- Verificar MAC
- Filtragem espacial

---

### Métricas de Validação

**Latência:**
- Inter-VM (Raw Socket): < 1ms
- Intra-VM (Shared Memory): < 10ms

**PTP (P5):**
- Offset médio: < 1ms
- Jitter: < 100us
- Drift rate: < 10ppm

**Pub/Sub (P4):**
- Response rate error: < 1% do período
- GCD correto para múltiplos interests
- Deduplicação de interests

**Segurança (P6):**
- 0% de mensagens com MAC inválido aceitas
- 100% de membros autenticados no grupo
- Timeout de 10s para membros inativos

---

## Logs e Debugging

**Wireshark:**
```bash
sudo wireshark -i eth0 -f "ether proto 0x88b5"
```

**Debug Logs:**
```bash
# Ativar em compile-time
CXXFLAGS += -DDEBUG

# Formato:
[timestamp] [NIC] Frame received from 52:54:00:12:34:10
[timestamp] [Protocol] Packet for port 1000
[timestamp] [Component] INTEREST seq=1 type=0x0001 period=4000000us
```

**Sniffer:**
```bash
# Salvar logs
./p5 2>&1 | tee logs/p5_run.log

# Analisar com script
python3 analyze_logs.py logs/p5_run.log
```

---

# PARTE IV: RESUMO DE DECISÕES ARQUITETURAIS

## Decisões Confirmadas

1. **IPC**: SEM POLLING - usar Observer/Observed com semáforos
2. **Quadrantes**: NÃO codificar no origin, é atributo separado em NIC
3. **RSUs**: 4 RSUs (VM0-VM3), uma por quadrante, SEMPRE líderes
4. **Booting**: RSUs sincronizam primeiro, depois veículos
5. **Filtragem Espacial**: NIC filtra antes de entregar para Protocol
6. **Interest Timeout**: Limpar ao trocar quadrante, timeout distribuído 5s
7. **Unicast/Broadcast**: Physical sempre broadcast, Protocol usa portas
8. **Relógio Intra-VM**: Todos compartilham kernel clock, não precisa PTP intra-VM
9. **Latências**: Inter-VM <1ms, Intra-VM <10ms, PTP offset <1ms

---

# PARTE V: CHECKLIST DE IMPLEMENTAÇÃO

## P1: Preparação
- [ ] `ethernet.h`: Address, FrameHeader, Frame
- [ ] `engine.h`: Interface base
- [ ] `raw_socket_engine.h`: AF_PACKET, sendto/recvfrom
- [ ] `nic.h`: send/receive frames, thread de RX
- [ ] Test: 5 VMs, broadcast funciona

## P2: Observer
- [ ] `observer.h`: Concurrent_Observer/Observed com semáforos
- [ ] NIC herda Observed, notifica por ethertype
- [ ] Thread RX bloqueia em recv(), notifica observers
- [ ] Test: Propagação instantânea (sem polling)

## P3: IPC
- [ ] `component_ipc_channel.h`: Ring buffer ÚNICO compartilhado (shmget/semget)
  - [ ] `initialize()`: Gateway cria ring (chamado primeiro)
  - [ ] `attach()`: Componentes se conectam (depois do Gateway)
  - [ ] `write()` e `read()` com semáforos
- [ ] `shared_memory_engine.h`: Apenas loopback (NIC→NIC, std::queue)
- [ ] **SEM POLLING**: Semáforos + Observer/Observed por porta
- [ ] **Proteção de threads**: Protocol faz `notify(dst_port)` → apenas observer correto acorda
- [ ] `protocol.h`: Thread IPC que lê ring e notifica observers por porta
- [ ] Protocol herda Observed, suporta broadcast (dst_port=0xFF)
- [ ] Test: Latência intra-VM < 10ms

## P4: Pub/Sub
- [ ] `message.h`: MessageType enum
- [ ] `interest_message.h`: InterestMessage struct
- [ ] `response_message.h`: ResponseMessage struct
- [ ] `communicator.h`: send/receive Messages
- [ ] `component.h`: can_produce, declare_interest, threads
- [ ] GCD calculation
- [ ] Barreira START
- [ ] Test: D1-D4, GCD correto, deduplicação

## P5: PTP
- [ ] `ptp_message.h`: PTPMessage, 2 mensagens consecutivas
- [ ] Protocol: ptp_master_thread (envia 2 msgs), ptp_slave_thread (calcula offset)
- [ ] Cálculo de offset: ((T2-T1)+(T3-T4))/2 **no Slave Protocol**
- [ ] **Ajuste de clock**: Implementar opção userspace + caps
- [ ] get_sync_timestamp_us()
- [ ] Test: Offset < 1ms, jitter < 100us

## P6: Segurança e Grupos
- [ ] `p6_security.h`: MACGenerator (XOR), GroupManager
- [ ] `join_message.h`: JoinMessage
- [ ] `key_distribution_message.h`: KeyDistributionMessage
- [ ] NIC: _current_quadrant, filtragem espacial (drop se quadrante diferente)
- [ ] **4 RSUs**: VM0-VM3, sempre líderes (sem eleição)
- [ ] **RSU0 master absoluta**: RSU1-3 fazem PTP como slaves da RSU0
- [ ] **Session key estática** por quadrante (gerada no boot da RSU)
- [ ] **Troca de quadrante**: Repetir PTP + JOIN + receber nova key antes de comunicar
- [ ] Booting: RSU0 → RSU1-3 sync → Veículos (PTP → JOIN → KEY → Communicate)
- [ ] Test: JOIN, KEY_DIST, MAC verification, spatial filtering, quadrant transitions

---


# CONCLUSÃO

Este documento fornece especificação completa e detalhada de todos os componentes do projeto. A implementação deve seguir a ordem P1→P6, validando cada etapa antes de avançar.

**Decisões Arquiteturais Confirmadas:**
1. **IPC**: Ring buffer ÚNICO, Gateway cria primeiro, notify por porta
2. **PTP**: Offset userspace, sincronizado na primeira execução
3. **P6 Quadrants**: Sempre repetir PTP + JOIN ao trocar quadrante
4. **P6 Security**: Chave estática por quadrante (gerada no boot)
5. **P6 RSU Sync**: RSU0 master absoluta, RSU1-3 slaves
6. **NIC Buffers**: Dropa pacotes se pool esgotado (como mundo real)
7. **Portas**: Hardcoded (0-999 controle, 1000+ componentes)
8. **Rate Limiting**: Não necessário (testar limites)

**Prioridades:**
1. **P5** (PTP): Garantir sincronização funcional
2. **P6** (Segurança): 4 RSUs, grupos, MAC, transições de quadrante

**Próximos Passos:**
1. Implementar P3 com novo design de IPC (ring único)
2. Implementar P5 completo (PTP simplificado)
3. Testar sincronização (offset, jitter)
4. Implementar P6 (4 RSUs, grupos, MAC, quadrantes)
5. Validação final com métricas e testes de estresse

---

## ANEXO: Questões Pendentes

### 1. Compilação do initramfs.cpio

**Pergunta:** Como compilar/atualizar o arquivo `initramfs.cpio` a partir do busybox existente na pasta `busybox/`?

**Contexto:**
- O Makefile atual tem targets que usam `initramfs.cpio` para criar imagens QEMU
- Existe uma pasta `busybox/` no projeto com ferramentas de userspace
- Seria útil ter um target no Makefile (ex: `make initramfs`) que:
  1. Compile o busybox (se necessário)
  2. Crie uma estrutura de diretórios base (bin/, sbin/, usr/, etc.)
  3. Copie binários do busybox
  4. Gere o arquivo `initramfs.cpio` final

**Informações necessárias:**
- Qual a estrutura correta de diretórios para o initramfs?
- Precisa compilar o busybox do zero ou já existe pré-compilado?
- Quais arquivos/binários devem estar incluídos no initramfs mínimo?
- Como gerar corretamente o cpio com newc format?
- Exemplo de comando completo para criar initramfs funcional?

**Objetivo:** Automatizar geração de initramfs para facilitar testes em QEMU sem depender de arquivos pré-compilados.

---

**Autor:** Compilado a partir de instruções do professor, prompts detalhados e notas de aula.
**Data:** 2025-11-18
**Versão:** 2.0 - Instruções Consolidadas com Decisões Arquiteturais Finais
