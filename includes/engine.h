#pragma once

#include <cstdint>
#include "ethernet.h"

// EngineBase:
//  - FrameType: tipo do frame (ex: Ethernet::Frame)
//  - fornece interface mínima para Engines concretas (raw socket, shm, etc.)
template <typename FrameType>
class EngineBase
{
public:
    using Frame    = FrameType;
    using Address  = Ethernet::Address;
    using Protocol = Ethernet::Protocol;

    // Callback básico para notificar recepção assíncrona de um frame pronto
    using RxCallback = void(*)(Frame*);

    explicit EngineBase(RxCallback cb = nullptr)
        : _rx_callback(cb)
    {}

    virtual ~EngineBase() = default;

    // Abre recursos (socket, shm, etc.)
    virtual bool open()  = 0;
    virtual void close() = 0;

    // Envia dados como um frame
    // (NIC pode usar isso por baixo de send(Buffer*) ou send(dst, prot, data, size))
    virtual int send_frame(const Address& dst,
                           Protocol prot,
                           const void* data,
                           unsigned int size) = 0;

    // Recebe dados (modo bloqueante ou não, à escolha da Engine concreta)
    virtual int receive_frame(Address* src,
                              Address* dst,
                              Protocol* prot,
                              void* data,
                              unsigned int size) = 0;

protected:
    // Usado pela Engine concreta para avisar a camada de cima
    // quando um frame completo foi recebido de forma assíncrona.
    void notify_rx(Frame* frame)
    {
        if (_rx_callback) {
            _rx_callback(frame);
        }
    }

private:
    RxCallback _rx_callback;
};
