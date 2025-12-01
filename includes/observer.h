#pragma once

#include <mutex>
#include <condition_variable>
#include <queue>
#include <vector>
#include <algorithm>
#include <iostream>

// =======================================================
// Concurrent_Observer / Concurrent_Observed
// =======================================================

template<typename D, typename C = void>
class Concurrent_Observer; // fwd

template<typename D, typename C = void>
class Concurrent_Observed
{
    friend class Concurrent_Observer<D, C>;

public:
    using Observed_Data       = D;
    using Observing_Condition = C;
    using Observer            = Concurrent_Observer<D, C>;

private:
    struct Entry {
        Observer *observer;
        C         condition;
    };

public:
    Concurrent_Observed()  = default;
    ~Concurrent_Observed() = default;

    // anexa observador para condição 'c'
    void attach(Observer *o, C c) {
        std::lock_guard<std::mutex> lock(_mutex);
        _observers.push_back({o, c});
    }

    // remove observador para condição 'c'
    void detach(Observer *o, C c) {
        std::lock_guard<std::mutex> lock(_mutex);
        auto it = std::remove_if(_observers.begin(), _observers.end(),
                                 [&](const Entry &e) {
                                     return e.observer == o && e.condition == c;
                                 });
        _observers.erase(it, _observers.end());
    }

    // notifica todos os observers interessados na condição 'c'
    bool notify(C c, D *d) {
        std::vector<Observer *> to_notify;
        {
            std::lock_guard<std::mutex> lock(_mutex);
            for (auto &e : _observers) {
                if (e.condition == c) {
                    to_notify.push_back(e.observer);
                }
            }
        }

        bool notified = false;
        for (auto *obs : to_notify) {
            obs->update(c, d);
            notified = true;
        }
        return notified;
    }

    // notifica TODOS os observers (broadcast - ignora condição)
    // Usado para mensagens broadcast (port 255)
    bool notify_all(C c, D *d) {
        std::vector<Observer *> to_notify;
        {
            std::lock_guard<std::mutex> lock(_mutex);
            for (auto &e : _observers) {
                // Notify ALL observers, regardless of condition
                to_notify.push_back(e.observer);
            }
        }

        bool notified = false;
        for (auto *obs : to_notify) {
            obs->update(c, d);
            notified = true;
        }
        return notified;
    }

private:
    std::mutex        _mutex;
    std::vector<Entry> _observers;
};

template<typename D, typename C>
class Concurrent_Observer
{
    friend class Concurrent_Observed<D, C>;

public:
    using Observed_Data       = D;
    using Observing_Condition = C;

    Concurrent_Observer()  = default;
    ~Concurrent_Observer() = default;

    // chamada pelo Observed (thread produtora)
    void update(C c, D *d) {
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _data.push(d);
        }
        _cv.notify_one();
    }

    // bloqueia até existir um dado novo
    D * updated() {
        std::unique_lock<std::mutex> lock(_mutex);
        _cv.wait(lock, [&]{ return !_data.empty(); });
        D *front = _data.front();
        _data.pop();
        return front;
    }

    

private:
    std::mutex              _mutex;
    std::condition_variable _cv;
    std::queue<D*>          _data;
};

// =======================================================
// Aliases para bater com a API do enunciado
// =======================================================

template <typename T, typename Condition = void>
using Conditional_Data_Observer = Concurrent_Observer<T, Condition>;

template <typename T, typename Condition = void>
using Conditionally_Data_Observed = Concurrent_Observed<T, Condition>;
