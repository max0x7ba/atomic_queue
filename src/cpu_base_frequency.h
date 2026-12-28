/* -*- mode: c++; c-basic-offset: 4; indent-tabs-mode: nil; tab-width: 4 -*- */
#ifndef CPU_BASE_FREQUENCY_H_INCLUDED
#define CPU_BASE_FREQUENCY_H_INCLUDED

// Copyright (c) 2019 Maxim Egorushkin. MIT License. See the full licence in file LICENSE.

#include <vector>
#include <string>

namespace std { class thread; }

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

namespace atomic_queue {

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

struct CoreInfo {
    unsigned hw_thread_id;
    unsigned socket_id;
    unsigned core_id;
};

struct CpuInfo {
    std::string model_name;
    double ghz;
    std::vector<CoreInfo> cores;

    CpuInfo();

    void log(char const* clock_name) const noexcept;

    std::vector<unsigned> hw_thread_ids() const;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void set_default_thread_affinity(unsigned hw_thread_id) noexcept;

void set_thread_affinity(unsigned hw_thread_id);
void set_thread_affinity(unsigned hw_thread_id, std::thread&); // When set_default_thread_affinity is unavailable.
// void reset_thread_affinity();

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

struct EnvBits64 {
    using U = unsigned long long;
    U value;

    EnvBits64(char const* env_name, U default_bits=0);
    EnvBits64(char const* env_name, U default_bits, U min, U max);
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////


} // namespace atomic_queue

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#endif // CPU_BASE_FREQUENCY_H_INCLUDED
