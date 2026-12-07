// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <pthread.h>

namespace Gr2Port::Horizon {
int StartThread(pthread_t& handle, void* (*entry)(void*), std::size_t stack_size, bool detached);
}
