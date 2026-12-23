// The least of PengVIn that upstream's whole-plugin tests need: a log, and
// memory reads that fail on a bad address instead of crashing.
//
// Copyright (C) 2026 Wheel Bridge contributors. License: GPL-3.0-or-later.
#include "Internal.h"

#include <pengvin_mod.h>

#include <sys/uio.h>
#include <unistd.h>

namespace {
const bool ready = [] {
    static pengvin_host_api_t host{};
    host.log = [](auto...) {};
    host.memory.read = [](uintptr_t at, uint8_t* out, size_t n) {
        iovec to{out, n}, from{reinterpret_cast<void*>(at), n};
        return process_vm_readv(getpid(), &to, 1, &from, 1, 0) == static_cast<ssize_t>(n);
    };
    wb::lnx::g_host = &host;
    return true;
}();
}  // namespace
