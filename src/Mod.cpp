// LeviLamina's global allocation overrides belong in exactly one translation unit.
#define LL_MEMORY_OPERATORS
#include <ll/api/memory/MemoryOperators.h>
#include <ll/api/mod/RegisterHelper.h>

#include <atomic>

namespace rtx {
bool start() noexcept;
bool stop() noexcept;
}

namespace {
class RtxFirstPerson {
    // Refuse a nested transition. A failed stop must also prevent hot unload.
    enum class State { idle, starting, active, stopping };
    std::atomic<State> state{State::idle};

public:
    bool load() noexcept { return true; }

    bool enable() noexcept {
        auto expected = State::idle;
        if (!state.compare_exchange_strong(expected, State::starting))
            return expected == State::active;
        const bool success = rtx::start();
        state.store(success ? State::active : State::idle);
        return success;
    }

    bool disable() noexcept {
        auto expected = State::active;
        if (!state.compare_exchange_strong(expected, State::stopping))
            return expected == State::idle;
        const bool success = rtx::stop();
        state.store(success ? State::idle : State::active);
        return success;
    }

    bool unload() noexcept { return disable(); }
};

RtxFirstPerson mod;
}

LL_REGISTER_MOD(RtxFirstPerson, mod)
