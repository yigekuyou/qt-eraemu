// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <mutex>
#include <stdexcept>
#include <thread>

// GraphicsStore, the atlas/provider caches and script text encoding currently
// share one process domain. Legacy synchronous engines may share it on their
// single thread. An asynchronous interpreter must own it exclusively, including
// against legacy engines, before any engine member initializes those globals.
class RuntimeDomainLease {
public:
    enum class Mode { Synchronous, Threaded };
    explicit RuntimeDomainLease(Mode mode = Mode::Synchronous) : m_mode(mode) {
        auto& domain = state();
        std::lock_guard lock(domain.mutex);
        if (domain.threaded || (mode == Mode::Threaded && domain.synchronous)
            || (domain.synchronous && domain.owner != std::this_thread::get_id()))
            throw std::logic_error("Emuera process graphics/encoding domain is already owned: concurrent actors or legacy engines are unsupported");
        if (mode == Mode::Threaded) domain.threaded = true;
        else { ++domain.synchronous; domain.owner = std::this_thread::get_id(); }
    }
    ~RuntimeDomainLease() {
        auto& domain = state();
        std::lock_guard lock(domain.mutex);
        if (m_mode == Mode::Threaded) domain.threaded = false;
        else --domain.synchronous;
    }
    RuntimeDomainLease(const RuntimeDomainLease&) = delete;
    RuntimeDomainLease& operator=(const RuntimeDomainLease&) = delete;
private:
    struct Domain { std::mutex mutex; unsigned synchronous = 0; bool threaded = false; std::thread::id owner; };
    static Domain& state() { static Domain domain; return domain; }
    Mode m_mode;
};
