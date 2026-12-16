#include "hardware/worker_wait.h"
#include <iostream>
#include <stdexcept>

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition))                                                                          \
            throw std::runtime_error(#condition);                                                  \
    } while (false)

int main() {
    using flint::hardware::workerWaitTicks;
    try {
        constexpr uint64_t UntilNotification = UINT32_MAX;
        unsigned reads{};
        // Advance past the deadline if the scheduler reads the clock twice.
        const auto crossing = [&]() -> uint64_t { return ++reads == 1 ? 99 : 102; };
        CHECK(workerWaitTicks(UINT64_MAX, 1, UntilNotification, crossing) == UntilNotification);
        CHECK(reads == 0);
        const auto ticks = workerWaitTicks(100, 1, UntilNotification, crossing);
        std::cout << "Worker deadline crossing: " << ticks << " ticks, " << reads << " reads\n";
        CHECK(ticks == 2 && reads == 1);
        constexpr auto at = []() -> uint64_t { return 100; };
        CHECK(workerWaitTicks(99, 1, UntilNotification, at) == 1);
        CHECK(workerWaitTicks(100, 1, UntilNotification, at) == 1);
        CHECK(workerWaitTicks(109, 10, UntilNotification, at) == 1);
        CHECK(workerWaitTicks(110, 10, UntilNotification, at) == 2);
        CHECK(workerWaitTicks(UINT64_MAX - 1, 1, UntilNotification, at) == UntilNotification - 1);
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
