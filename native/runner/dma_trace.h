#pragma once
#include <cstdlib>

namespace drakengard {
// Routine transfer details are opt-in for the lifetime of the process.
inline bool dmaTraceEnabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("DRAKENGARD_DMA_TRACE");
        return value && value[0] == '1' && value[1] == '\0';
    }();
    return enabled;
}
}
