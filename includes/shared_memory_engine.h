#pragma once

#include <functional>
#include "ethernet.h"

/**
 * SharedMemoryEngine (stub): engine intra-VM mínima.
 * Não gerencia memória compartilhada; apenas fornece callback de RX para a NIC.
 * A entrega real é tratada por camadas superiores (Communicator/Protocol).
 */
class SharedMemoryEngine {
public:
    using Frame = Ethernet::Frame;
    using RxCallback = std::function<void(const Frame&)>;

    explicit SharedMemoryEngine(const Ethernet::Address& configured_mac)
        : _mac(configured_mac) {}

    ~SharedMemoryEngine() = default;

    // API mínima compatível com NIC
    bool open() { _open = true; return true; }
    void close() { _open = false; }
    void set_rx_callback(RxCallback cb) { _rx_callback = std::move(cb); }

    // Para tráfego intra-VM, apenas aciona o callback imediatamente
    int send(const Frame& frame) {
        if (!_open) return -1;
        if (_rx_callback) { _rx_callback(frame); }
        return static_cast<int>(frame.payload_size);
    }

private:
    bool _open {false};
    Ethernet::Address _mac{};
    RxCallback _rx_callback;
};