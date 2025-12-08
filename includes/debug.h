#pragma once

#include <atomic>
#include <mutex>
#include <iostream>

// Classe de debug simples: habilitável e thread-safe.
// Use Debug::set_enabled(true/false) para ligar/desligar.
// Use Debug::log(args...) para imprimir quando habilitado.
class Debug {
public:
    static void set_enabled(bool v) { s_enabled.store(v, std::memory_order_relaxed); }
    static bool is_enabled() { return s_enabled.load(std::memory_order_relaxed); }

    /**
     * reset_after_fork() - Call this in child process immediately after fork()!
     * After fork(), if parent thread held s_mutex, child inherits it locked,
     * causing deadlock. This reinitializes the mutex to unlocked state.
     */
    static void reset_after_fork() {
        // Placement new to reinitialize the mutex in-place
        new (&s_mutex) std::mutex();
    }

    template <typename... Args>
    static void log(Args&&... args) {
        if (!is_enabled()) return;
        std::lock_guard<std::mutex> lock(s_mutex);
        (std::cout << ... << args) << std::endl;
    }

    template <typename... Args>
    static void log_noendl(Args&&... args) {
        if (!is_enabled()) return;
        std::lock_guard<std::mutex> lock(s_mutex);
        (std::cout << ... << args);
    }

private:
    static inline std::atomic<bool> s_enabled{false}; // desabilitado para reduzir overhead (mude para true para debug)
    static inline std::mutex s_mutex;
};