#pragma once
#include <flint/core.h>

namespace flint::firmware {
// A fixed, read-only request from the local Core owner. No transport frame,
// client identity or payload is accepted here. Only return the motion flag.
// Failure to read a valid preference opts out of the transition.
inline bool reducedMotion(Core &core) {
    // Session zero follows the SDK system UI convention for local actions.
    Session owner{.authenticated = true, .compatible = true, .id = 0};
    const auto reply = core.handle({Method::settings_get, 1, false, {}}, owner);
    Reader reader{reply.payload};
    if (reader.n(2) != unsigned(Error::ok))
        return true;
    const auto count = reader.n(2);
    bool reduced = true;
    for (unsigned i = 0; i < count && reader.valid; ++i) {
        const auto key = reader.text(64);
        const auto value = reader.text();
        if (key == "reduce_motion")
            reduced = value != "0";
    }
    return !reader.done() || reduced;
}
} // namespace flint::firmware
