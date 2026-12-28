#pragma once

#include "ps2_runtime.h"

namespace drakengard {

// Like the scheduler's hasFunction/lookupFunction pair, a miss leaves dispatch
// history untouched so the scheduler can report it with its own context.
PS2Runtime::RecompiledFunction lookupEeDispatch(uint32_t address);

}
