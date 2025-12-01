# INE5424 – P6: Resumo para Apresentação

## 1) Objetivo do P6
- Integrar o sistema a um cenário com quadrantes e RSUs (unidades de beira de estrada).
- Garantir autenticação e agrupamento por **MAC** e **chaves de sessão**.
- Filtrar tráfego por quadrante, mantendo baixa latência e alta disponibilidade.
- Evoluir o protocolo com sincronização de tempo (PTP) e políticas de acesso.

## 2) Cenário e Requisitos (Instrucoes_completas.md)
- **Quadrantes**: o mapa é segmentado em quadrantes; cada nó pertence a um quadrante ativo.
- **RSUs**: cada quadrante é atendido por uma ou mais RSUs (mestres/escravos PTP).
- **Autenticação**: nós ingressam em grupos via MAC e chaves de sessão fornecidas por um gerenciador.
- **Comunicação**: mensagens devem circular apenas dentro do quadrante correto (isolamento lógico).
- **Sincronização**: PTP mestre/escravo por RSU para timekeeping consistente no quadrante.
- **Observabilidade**: métricas de latência por hop/quadrante e logs de eventos críticos.

## 3) Arquitetura P6

### Quadrantes e RSUs
- Cada nó mantém seu `quadrante atual` e uma relação com RSUs do quadrante.
- RSUs expõem serviços para registro, distribuição de chaves/mac e sincronização.

### Gerenciamento de Grupo e MAC
- **GroupManager**: autoriza participação e distribui chaves de sessão para o quadrante.
- **MACGenerator**: gera/valida MACs por quadrante e por tópico/fluxo.
- Decisão: separar responsabilidades em dois componentes para clareza e testabilidade.

### NIC e Filtragem por Quadrante
- **NIC** passa a ter `current_quadrant` e aplica filtro local de envio/recebimento.
- Decisão: filtrar o mais cedo possível (na NIC) para evitar tráfego inútil.

### Protocolo e PTP
- Protocolo coordena registro no quadrante, handshake com RSUs e controle PTP (`ptp_master`/`ptp_slave`).
- Decisão: threads dedicadas para PTP reduzem jitter em processamento de mensagens.

### Mensageria e Criptografia
- Mensagens encapsulam metadados de P6: `quadrant_id`, `mac`, `session_key_id`.
- Decisão: adicionar metadados sem quebrar a interface existente; validar no recebimento.

### Canal e Communicator
- Channel/Communicator tratam roteamento por quadrante e aplicação de políticas (auth+filter).
- Decisão: manter API estável; internamente, aplicar validação P6 antes de publicação.

## 4) Fluxos Principais

### Fluxo de Bootstrapping
- Nó inicia, descobre RSU do quadrante, solicita registro ao **GroupManager**.
- Recebe `MAC` e `session_key`, configura NIC e Protocol; inicia PTP com RSU.

### Fluxo de Autenticação e Session Key
- Ao enviar, o **Communicator** embute `mac` e `session_key_id`.
- No recebimento, valida `mac` e chave ativa do quadrante; rejeita se inválido.

### Fluxo de Publicação/Assinatura
- Publisher envia para `topic` com `quadrant_id`.
- Subscriber recebe apenas se `quadrant_id` coincide e `mac`/chave são válidos.

### Falha e Troca de Quadrante
- NIC detecta mudança de quadrante; Protocol re-negocia com nova RSU.
- Revalida MAC/chaves e ressincroniza PTP; limpa caches do quadrante anterior.

## 5) Decisões de Projeto

- **Isolamento por quadrante**: reduz broadcast desnecessário e melhora latência local.
- **Autenticação por MAC + chave**: combinação robusta contra spoofing simples.
- **PTP dedicado**: separação de threads para tempo estável e previsível.
- **Validação próxima da NIC**: elimina tráfego inválido cedo, economiza CPU/IO.
- **Compatibilidade de API**: manter `Communicator` e `Channel` estáveis para P1–P5.

## 6) Mudanças no Código (pontos de entrada)

> Observação: os caminhos/nomes exatos podem variar conforme seu repositório; abaixo estão locais típicos e como procurar por eles.

- `include/network/nic.hpp`
  - Adição: `current_quadrant` (ex.: `uint16_t current_quadrant;`).
  - Métodos: `set_current_quadrant(...)`, `applies_quadrant_filter(...)`.
  - Procure por: `current_quadrant`, `quadrant_filter`.

- `include/protocol.hpp`
  - Integra **GroupManager** e **MACGenerator**; gerência de sessão/handshake.
  - Threads PTP: `ptp_master_thread`, `ptp_slave_thread`.
  - Procure por: `GroupManager`, `MACGenerator`, `ptp_master`, `ptp_slave`.

- `include/message.hpp`
  - Metadados P6: `quadrant_id`, `mac`, `session_key_id`.
  - Serialização/Validação atualizadas.
  - Procure por: `session_key_id`, `mac`, `quadrant_id`.

- `include/communicator.hpp`
  - Envio/recebimento com validação de `mac` e `quadrant_id`.
  - Integração com **Protocol** para chaves de sessão.
  - Procure por: `validate_mac`, `attach_session_key`, `publish_quadrant`.

- `include/channel.hpp`
  - Roteamento por quadrante; seleção de RSU/engine apropriado.
  - Procure por: `route_by_quadrant`, `rsu_endpoint`.

- `include/network/ethernet.hpp`
  - Ajustes de frame/tag (ex.: `ethertype`/`vlan_tag`) para P6 quando aplicável.
  - Procure por: `ETHERTYPE_P6`, `vlan_tag`.

- `include/observer.hpp`
  - Observabilidade adicionada para quadrante/latências por hop.
  - Procure por: `quadrant_metrics`, `latency_by_quadrant`.

- `include/rawsocket_engine.hpp` e `include/sharedmemory_engine.hpp`
  - Aplicam filtro por quadrante antes de I/O.
  - Procure por: `filter_quadrant_before_send`, `discard_invalid_quadrant`.

- `include/component.hpp`
  - Hooks/callbacks para troca de quadrante e revalidação de sessão.
  - Procure por: `on_quadrant_change`, `on_session_renewal`.

- `include/p6/mac_generator.hpp` (novo)
  - API: `generate_mac(topic, quadrant)`, `validate_mac(...)`.
  - Integração com **Protocol**.

- `include/p6/group_manager.hpp` (novo)
  - API: `register_node(...)`, `issue_session_key(...)`, `revoke(...)`.
  - Integra RSU e políticas de acesso.

- `src/p6_main.cpp` (novo)
  - Orquestração do P6: bootstrap, registro, PTP, ciclo principal.
  - Procure por: `p6_main`, `bootstrap_quadrant`.

- `scripts/analyze_latencies.py`
  - Métricas para P6: latência por quadrante, por RSU, jitter PTP.
  - Procure por: `quadrant_latency`, `ptp_jitter`.

- `Makefile`
  - Novo alvo `p6`: compila binário P6 e dependências novas.
  - Procure por: `p6:`, `SRC_P6`, `OBJ_P6`.

## 7) Testes e Validação

- **Funcional**: ingressar/saída de quadrante, rejeição de mensagens inválidas.
- **Desempenho**: latências por hop/quadrante; impacto de PTP dedicado.
- **Resiliência**: troca de RSU, revogação/renovação de chave, falhas de rede.
- **Scripts**: usar `scripts/analyze_latencies.py` para gráficos e resumos.

## 8) Como Encontrar as Mudanças no Seu Código

- Pesquise por:
  - `current_quadrant`, `quadrant_id`
  - `GroupManager`, `MACGenerator`
  - `session_key`, `session_key_id`
  - `ptp_master`, `ptp_slave`
  - `validate_mac`, `quadrant_filter`
  - `p6_main`, `ETHERTYPE_P6`
- Verifique estes arquivos (ou equivalentes no seu projeto):
  - `include/network/nic.hpp`, `include/protocol.hpp`
  - `include/message.hpp`, `include/communicator.hpp`, `include/channel.hpp`
  - `include/network/ethernet.hpp`, `include/observer.hpp`
  - `include/rawsocket_engine.hpp`, `include/sharedmemory_engine.hpp`
  - `include/p6/mac_generator.hpp`, `include/p6/group_manager.hpp`
  - `src/p6_main.cpp`, `scripts/analyze_latencies.py`, `Makefile`

## 9) Próximos Passos (para apresentação)

- Slide de **Objetivos** e **Cenário**: quadrantes, RSUs, auth.
- Slide de **Arquitetura**: blocos (NIC, Protocol, MAC/Group, PTP).
- Slide de **Fluxos**: bootstrapping, autenticação, pub/sub, failover.
- Slide de **Decisões**: por que cada escolha e trade-offs.
- Slide de **Código**: onde foram as mudanças (por arquivo).
- Slide de **Resultados**: métricas de latência e observabilidade.
- Slide de **Conclusões** e próximos incrementos.

## 10) Notas Finais
- Se algum caminho não existir no seu repositório, alinhe com os equivalentes locais (os nomes acima são guias).
- Priorize demonstrar: isolamento por quadrante, autenticação por MAC/chave, PTP dedicado e impacto em latência.