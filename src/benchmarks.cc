/* -*- mode: c++; c-basic-offset: 4; indent-tabs-mode: nil; tab-width: 4 -*- */

// Copyright (c) 2019 Maxim Egorushkin. MIT License. See the full licence in file LICENSE.

#include "atomic_queue/atomic_queue.h"
#include "atomic_queue/barrier.h"
#include "atomic_queue/atomic_queue_mutex.h"

#include <boost/lockfree/queue.hpp>
#include <boost/lockfree/spsc_queue.hpp>

#if ! ATOMIC_QUEUE_BENCHMARKS_MIN

#include <xenium/michael_scott_queue.hpp>
#include <xenium/ramalhete_queue.hpp>
#include <xenium/vyukov_bounded_queue.hpp>
#include <xenium/reclamation/generic_epoch_based.hpp>

#include <tbb/concurrent_queue.h>
#include <tbb/spin_mutex.h>

#include "moodycamel.h"

#include <rigtorp/SPSCQueue.h>

#endif // ATOMIC_QUEUE_BENCHMARKS_MIN

#include "cpu_base_frequency.h"
#include "huge_pages.h"
#include "benchmarks.h"

#include <algorithm>
#include <climits>
#include <clocale>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

using std::uint64_t;
using std::int64_t;

using std::printf;
using std::fprintf;

using namespace ::atomic_queue;
namespace A = ::atomic_queue;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

namespace {

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

int constexpr N_MSG = 1'000'000;
int constexpr RUNS = 3;

struct Options : EnvBits64 {
    using EnvBits64::EnvBits64;

    ATOMIC_QUEUE_INLINE constexpr auto       minimal() const noexcept { return value & 1; };

    ATOMIC_QUEUE_INLINE constexpr auto  no_ping_pong() const noexcept { return value & 2; };
    ATOMIC_QUEUE_INLINE constexpr auto no_throughput() const noexcept { return value & 4; };

    ATOMIC_QUEUE_INLINE constexpr auto  no_variant_a() const noexcept { return value & 8; };
    ATOMIC_QUEUE_INLINE constexpr auto  no_variant_b() const noexcept { return value & 16; };
    ATOMIC_QUEUE_INLINE constexpr auto  no_variant_1() const noexcept { return value & 32; };
    ATOMIC_QUEUE_INLINE constexpr auto  no_variant_2() const noexcept { return value & 64; };

    ATOMIC_QUEUE_INLINE constexpr auto       no_spsc() const noexcept { return value & 128; };
};

struct Params {
    Options options{"AQB"};
    int n_msg = EnvBits64{"AQN", N_MSG, 1, INT_MAX}.value;
    std::vector<unsigned> hw_thread_ids;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Similar to boost::type<>.
template<class T>
struct Type {
    using type = T;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

using sum_t = unsigned long long;
using isum_t = long long;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class P>
struct Range {
    P p, q;
    auto begin() const noexcept { return p; }
    auto end() const noexcept { return q; }
};

template<class P> Range<P> as_range(P p, P q) noexcept { return {p, q}; }
template<class P> Range<P> as_range(P p, size_t n) noexcept { return {p, p + n}; }

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// #define ATOMIC_QUEUE_RDTSC 0
#ifndef ATOMIC_QUEUE_RDTSC
#   if __x86_64__ || _M_X64 || __i386__ || _M_IX86
#       define ATOMIC_QUEUE_RDTSC 1
#   else
#       define ATOMIC_QUEUE_RDTSC 0
#   endif
#endif

#if ATOMIC_QUEUE_RDTSC

using cycles_t = decltype(__rdtsc());

char const clock_name[] = "RDTSC";

ATOMIC_QUEUE_SINLINE cycles_t cycles() noexcept {
    // If software requires RDTSC to be executed only after all previous instructions have executed and all previous loads are
    // globally visible, it can execute LFENCE immediately before RDTSC.
    _mm_lfence();
    return __rdtsc();
}

#else

using cycles_t = uint64_t;

char const clock_name[] = "CLOCK_MONOTONIC_RAW";

ATOMIC_QUEUE_SINLINE cycles_t cycles() noexcept {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
    constexpr cycles_t n_nsec = 1'000'000'000;
    return as_unsigned(t.tv_sec) * n_nsec + as_unsigned(t.tv_nsec); // Never sign-extend anything here.
}

#endif

static_assert(std::is_unsigned<cycles_t>::value, "Invalid cycles_t.");
using icycles_t = std::make_signed<cycles_t>::type; // Signed integers convert into double with one AVX instruction, unlike unsigned.
cycles_t constexpr CYCLES_MAX = -1;

double TSC_TO_SECONDS = 1e9; // Updated in main.

ATOMIC_QUEUE_SINLINE double to_seconds(icycles_t cycles) noexcept {
    return cycles / TSC_TO_SECONDS;
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class Queue>
struct BoostSpScAdapter : Queue {
    using T = typename Queue::value_type;

    ATOMIC_QUEUE_INLINE void push(T element) {
        while(!this->Queue::push(element))
            spin_loop_pause();
    }

    ATOMIC_QUEUE_INLINE T pop() {
        T element;
        while(!this->Queue::pop(element))
            spin_loop_pause();
        return element;
    }
};

template<class Queue>
struct BoostQueueAdapter : BoostSpScAdapter<Queue> {
    using T = typename Queue::value_type;

    ATOMIC_QUEUE_INLINE void push(T element) {
        while(!this->Queue::bounded_push(element))
            spin_loop_pause();
    }
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template <class T>
struct region_guard_traits{
    struct region_guard { constexpr region_guard() noexcept = default; };
};

template <class T>
using region_guard_t = typename region_guard_traits<T>::region_guard;

#if ! ATOMIC_QUEUE_BENCHMARKS_MIN

using Reclaimer = xenium::reclamation::new_epoch_based<>;

template<class Queue>
struct XeniumQueueAdapter : Queue {
    using T = typename Queue::value_type;

    ATOMIC_QUEUE_INLINE T pop() {
        T element;
        while(!this->Queue::try_pop(element))
            spin_loop_pause();
        return element;
    }
};

template <class T, class... Policies>
struct region_guard_traits<xenium::michael_scott_queue<T, Policies...>> {
    using region_guard = typename xenium::michael_scott_queue<T, Policies...>::region_guard;
};
template <class T, class... Policies>
struct region_guard_traits<xenium::ramalhete_queue<T, Policies...>> {
    using region_guard = typename xenium::ramalhete_queue<T, Policies...>::region_guard;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class T>
struct RigtorpSpScAdapter : rigtorp::SPSCQueue<T, HugePageAllocator<T>> {
    using Queue = rigtorp::SPSCQueue<T, HugePageAllocator<T>>;
    using value_type = T;

    ATOMIC_QUEUE_INLINE explicit RigtorpSpScAdapter(size_t capacity)
        : Queue(capacity)
    {
        assert(is_suitably_aligned(this));
    }

    ATOMIC_QUEUE_INLINE T pop() {
        T element;
        while(!this->Queue::try_pop(element))
            spin_loop_pause();
        return element;
    }
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#endif // ATOMIC_QUEUE_BENCHMARKS_MIN

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class Queue, size_t Capacity>
struct TbbAdapter : RetryDecorator<Queue> {
    ATOMIC_QUEUE_INLINE TbbAdapter() {
        this->set_capacity(Capacity);
    }
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

using Allocator = HugePageAllocator<unsigned>;
using BoostAllocator = boost::lockfree::allocator<Allocator>;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// According to my benchmarking, it looks like the best performance is achieved with the following parameters:
// * For SPSC: SPSC=true,  MINIMIZE_CONTENTION=false, MAXIMIZE_THROUGHPUT=false.
// * For MPMC: SPSC=false, MINIMIZE_CONTENTION=true,  MAXIMIZE_THROUGHPUT=true.
// However, I am not sure that conflating these 3 parameters into 1 would be the right thing for every scenario.
template<unsigned C, bool SPSC, bool MINIMIZE_CONTENTION, bool MAXIMIZE_THROUGHPUT>
struct QueueTypes {
    using T = unsigned;

    // For atomic elements only.
    using AtomicQueue =                            RetryDecorator<A::AtomicQueue<T, C, T{}, MINIMIZE_CONTENTION, MAXIMIZE_THROUGHPUT, false, SPSC>>;
    using OptimistAtomicQueue =                                   A::AtomicQueue<T, C, T{}, MINIMIZE_CONTENTION, MAXIMIZE_THROUGHPUT, false, SPSC>;
    using AtomicQueueB =        RetryDecorator<CapacityArgAdaptor<A::AtomicQueueB<T, Allocator, T{}, MAXIMIZE_THROUGHPUT, false, SPSC>, C>>;
    using OptimistAtomicQueueB =               CapacityArgAdaptor<A::AtomicQueueB<T, Allocator, T{}, MAXIMIZE_THROUGHPUT, false, SPSC>, C>;

    // For non-atomic elements.
    using AtomicQueue2 =                     RetryDecorator<A::AtomicQueue2<T, C, MINIMIZE_CONTENTION, MAXIMIZE_THROUGHPUT, false, SPSC>>;
    using OptimistAtomicQueue2 =                            A::AtomicQueue2<T, C, MINIMIZE_CONTENTION, MAXIMIZE_THROUGHPUT, false, SPSC>;
    using AtomicQueueB2 = RetryDecorator<CapacityArgAdaptor<A::AtomicQueueB2<T, Allocator, MAXIMIZE_THROUGHPUT, false, SPSC>, C>>;
    using OptimistAtomicQueueB2 =        CapacityArgAdaptor<A::AtomicQueueB2<T, Allocator, MAXIMIZE_THROUGHPUT, false, SPSC>, C>;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

struct Times {
    std::atomic<cycles_t> t[2] = {};

    ATOMIC_QUEUE_INLINE void set(unsigned i) noexcept {
        t[i].store(cycles(), X);
    }

    ATOMIC_QUEUE_INLINE cycles_t get(unsigned i) const noexcept {
        return t[i].load(X);
    }
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

struct ThreadState {
    alignas(CACHE_LINE_SIZE)
    Times times;
    std::atomic<sum_t> sum = {};

    std::thread thread;
};
using ThreadStates = std::vector<ThreadState, HugePageAllocator<ThreadState>>;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

struct SharedState {
    // These remain constant.
    alignas(CACHE_LINE_SIZE)
    unsigned const n_producer_msg;
    unsigned n_threads = 0;

    void* queue0 = 0;
    void* queue1 = 0;

    ThreadState* const threads;
    unsigned const* ATOMIC_QUEUE_RESTRICT hw_thread_ids;

    // These are modified at the start.
    alignas(CACHE_LINE_SIZE)
    Barrier2 barrier;

    ATOMIC_QUEUE_INLINE SharedState(Params const* params, int n_threads, ThreadState* consumer_sums) noexcept
        : n_producer_msg((params->n_msg + (n_threads - 1)) / n_threads)
        , threads(consumer_sums)
        , hw_thread_ids{params->hw_thread_ids.data()}
        , barrier{{n_threads * 2u}}
    {
        assert(is_suitably_aligned(this));
    }

    ATOMIC_QUEUE_INLINE auto as_thread_range() const noexcept {
        return as_range(threads, n_threads);
    }

    ATOMIC_QUEUE_NOINLINE auto* use_this_thread() noexcept {
        set_thread_affinity(hw_thread_ids[n_threads]); // Use this thread#0 for the first producer. Pin to the same CPU.
        return threads + n_threads++;
    }

    template<class F>
    ATOMIC_QUEUE_NOINLINE void create_thread(F f) {
        auto& thr = threads[n_threads];
        unsigned const hw_thread_id = hw_thread_ids[n_threads];

#ifndef __FTLC__
        // Interposing pthread_create allows starting the new thread on another CPU.
        set_default_thread_affinity(hw_thread_id);
        thr.thread = std::thread(f, this, &thr);
#else
        // ftlc cannot interpose pthread_create.
        // Otherwise, the new FIFO thread ends up being placed on the current thread's CPU here.
        // That CPU runs only one of the two FIFO threads here, the other FIFO thread may wait for the CPU forever.
        // Pin the new thread to its CPU in the both code paths/threads to deschedule it off the current thread's CPU robustly.
        thr.thread = std::thread([f, this, i = n_threads] {
            set_thread_affinity(hw_thread_ids[i]);
            f(this, &threads[i]);
        });
        set_thread_affinity(hw_thread_id, thr.thread);
#endif

        ++n_threads;
    }

    ATOMIC_QUEUE_NOINLINE void join() {
        for(auto& thr : as_thread_range())
            if(thr.thread.joinable())
                thr.thread.join();
    }

    ATOMIC_QUEUE_NOINLINE cycles_t total_time() const noexcept {
        cycles_t first_start_time = CYCLES_MAX;
        cycles_t last_end_time = 0;

        for(auto& thr : as_thread_range()) {
            first_start_time = min_value(first_start_time, thr.times.get(0));
            last_end_time = max_value(last_end_time, thr.times.get(1));
        }

        if(ATOMIC_QUEUE_UNLIKELY(first_start_time >= last_end_time)) // Not expected to happen.
            std::abort();
        return last_end_time - first_start_time;
    }
};

struct SharedState2 : SharedState {
    ThreadState threads2[2];

    template<class... Args>
    constexpr ATOMIC_QUEUE_INLINE SharedState2(Params const* params, unsigned const (&cpus)[2])
        : SharedState{params, 1, threads2}
    {
        this->hw_thread_ids = cpus;
    }
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class Queue>
ATOMIC_QUEUE_NOINLINE void throughput_producer(SharedState* ctx0, ThreadState* thread0) {
#if ATOMIC_QUEUE_FULL_THROTTLE
    // Vacate the most desirable i386 registers with the shortest instruction encoding for more frequently accessed objects.
    // Move these rarely accessed objects into callee-saved [r12,15] registers, which often require 1-byte longer instruction encoding
    register auto* ctx asm("r14") = ctx0;
    register auto* thread asm("r15") = thread0;
    asm("": "+r"(ctx), "+r"(thread));
#else
    auto* ctx = ctx0;
    auto* thread = thread0;
#endif

    Queue* const queue = static_cast<Queue*>(ctx->queue0);
    [[maybe_unused]] region_guard_t<Queue> guard;
    ProducerOf<Queue> producer{*queue};
    unsigned n = ctx->n_producer_msg;

    ctx->barrier.countdown();
    thread->times.set(0);

    do {
        producer.push(*queue, n);
#if ATOMIC_QUEUE_FULL_THROTTLE
        // memory_order_release doesn't prevent reordering of _subsequent_ loads and stores prior to the memory_order_release store.
        // gcc-14 reorders decrementing n earlier. This unnecessary eager reordering butchers branch fusion for dec + jne.
        // Hint the compiler to delay decrementing n prior to this point.
        asm(""::"r"(n));
#endif
    } while(ATOMIC_QUEUE_LIKELY(--n));

    thread->times.set(1);
}

template<class Queue>
ATOMIC_QUEUE_NOINLINE void throughput_consumer(SharedState* ctx0, ThreadState* thread0) {
#if ATOMIC_QUEUE_FULL_THROTTLE
    // Vacate the most desirable i386 registers with the shortest instruction encoding for more frequently accessed objects.
    // Move these rarely accessed objects into callee-saved [r12,15] registers, which often require 1-byte longer instruction encoding
    register sum_t sum asm("r13") = 1; // Allocate the most undesirable r13 for the sum, to avoid allocating r13 for anything else.
    register auto* ctx asm("r14") = ctx0;
    register auto* thread asm("r15") = thread0;
    asm("": "+r"(sum), "+r"(ctx), "+r"(thread));
#else
    sum_t sum = 1;
    auto* ctx = ctx0;
    auto* thread = thread0;
#endif

    Queue* const queue = static_cast<Queue*>(ctx->queue0);
    [[maybe_unused]] region_guard_t<Queue> guard;
    ConsumerOf<Queue> consumer{*queue};
    unsigned n;

    ctx->barrier.countdown();
    thread->times.set(0);

    do {
        n = consumer.pop(*queue);
#if ATOMIC_QUEUE_FULL_THROTTLE
        asm("":"+r"(sum));
#endif
        sum += n; // Includes stop value.
    } while(ATOMIC_QUEUE_LIKELY(n != 1));

    thread->sum.store(sum, X); // Set sums are +1 biased.
    thread->times.set(1);
}

template<class Queue>
ATOMIC_QUEUE_INLINE cycles_t time_throughput_once(Params const* params, int n_threads, bool alternative_placement, ThreadState* consumer_sums) {
    auto ctx = HugePages::instance->create_unique_ptr<SharedState>(params, n_threads, consumer_sums);
    auto queue = HugePages::instance->create_unique_ptr<Queue>(ContextOf<Queue>{n_threads, n_threads});
    ctx->queue0 = queue.get();

    auto* producer0 = ctx->use_this_thread(); // Use this thread#0 for the first producer.

    if(alternative_placement) {
        for(int i = 0; i < n_threads; ++i) {
            if(i) // This thread#0 is the first producer.
                ctx->create_thread(throughput_producer<Queue>);
            ctx->create_thread(throughput_consumer<Queue>);
        }
    } else {
        for(int i = 1; i < n_threads; ++i)  // This thread#0 is the first producer.
            ctx->create_thread(throughput_producer<Queue>);
        for(int i = 0; i < n_threads; ++i)
            ctx->create_thread(throughput_consumer<Queue>);
    }

    throughput_producer<Queue>(ctx.get(), producer0); // Use this thread#0 for the first producer.
    ctx->join();

    return ctx->total_time();
}

template<class Queue>
ATOMIC_QUEUE_NOINLINE void time_throughput(char const* name, Params const* params, int n_thread_min, int n_thread_max) {
    for(auto n_threads = n_thread_min; n_threads <= n_thread_max; ++n_threads) {
        int const n_producer_msg = (params->n_msg + (n_threads - 1)) / n_threads;
        int const n_msg = n_producer_msg * n_threads;
        isum_t const expected_sum = (n_producer_msg + 1) * .5 * n_producer_msg;
        double const expected_avg_sum_inv = 1. / expected_sum;

        for(bool alternative_placement : {false, true}) {
            // auto const n_producer_msg = n_msg / n_threads;
            cycles_t n_cycles_best = CYCLES_MAX;

            for(unsigned run = RUNS; run--; HugePages::instance->check_huge_pages_leaks(name)) {
                ThreadStates threads(n_threads * 2);
                cycles_t n_cycles = time_throughput_once<Queue>(params, n_threads, alternative_placement, threads.data());
                n_cycles_best = min_value(n_cycles_best, n_cycles);

                // Calculate the checksum.
                sum_t total_sum = 0;
                unsigned consumer_idx = 0;
                for(auto& thr : threads) {
                    auto consumer_sum = thr.sum.load(X);
                    // Set sums are +1 biased.
                    if(consumer_sum--) {
                        total_sum += consumer_sum;
                        // Verify that no consumer was starved.
                        auto consumer_sum_frac = as_signed(consumer_sum) * expected_avg_sum_inv;
                        // Verify that the consumer received at least 10% of its expected average consumer sum.
                        if(consumer_sum_frac < .1)
                            fprintf(stderr, "%s: producers: %u: consumer %u received too few messages: %.2lf%% of expected.\n",
                                    name, n_threads, consumer_idx, consumer_sum_frac);
                        ++consumer_idx;
                    }
                }
                // Verify that all messages were received exactly once: no duplicates, no omissions.
                if(isum_t total_sum_diff = total_sum - expected_sum * n_threads)
                    fprintf(stderr, "%s: wrong checksum error: producers: %u, expected_sum: %'lld, diff: %'lld.\n",
                            name, n_threads, expected_sum * n_threads, total_sum_diff);
            }

            double n_seconds_best = to_seconds(n_cycles_best);
            double msg_per_sec = n_msg / n_seconds_best;
            printf("%32s,%2u,%c: %'14.0f msg/sec\n", name, n_threads, alternative_placement ? 'i' : 's', msg_per_sec);
        }
    }
}

template<class Queue>
ATOMIC_QUEUE_INLINE void time_throughput_mpmc(char const* name, Params const* params, Type<Queue>, int n_thread_min = 1) {
    int const n_thread_max = params->hw_thread_ids.size() / 2;
    time_throughput<Queue>(name, params, n_thread_min, n_thread_max);
}

template<class Queue>
ATOMIC_QUEUE_INLINE void time_throughput_spsc(char const* name, Params const* params, Type<Queue>) {
    time_throughput<Queue>(name, params, 1, 1); // 1 producer and 1 consumer only.
}

ATOMIC_QUEUE_NOINLINE void run_throughput_benchmarks(Params const* params) {
    printf("---- Running throughput benchmarks with up to %zu CPUs, %'d messages, best of %d runs (higher is better) ----\n",
           params->hw_thread_ids.size() & -2, params->n_msg, RUNS);

    unsigned constexpr C = 128 * 1024; // Capacity.

    // The reference.
    if(ATOMIC_QUEUE_LIKELY(!params->options.no_spsc()))
        time_throughput_spsc("boost::lockfree::spsc_queue", params,
                             Type<BoostSpScAdapter<boost::lockfree::spsc_queue<unsigned, boost::lockfree::capacity<C>>>>{});

    using SPSC = QueueTypes<C, true, false, false>;
    using MPMC = QueueTypes<C, false, true, true>; // Enable MAXIMIZE_THROUGHPUT for 2 or more producers/consumers.

    if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_1())) {
        if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_a())) {
            if(ATOMIC_QUEUE_LIKELY(!params->options.no_spsc()))
                time_throughput_spsc("AtomicQueue", params, Type<SPSC::AtomicQueue>{});
            time_throughput_mpmc("AtomicQueue", params, Type<MPMC::AtomicQueue>{}, 2);

            if(ATOMIC_QUEUE_LIKELY(!params->options.no_spsc()))
                time_throughput_spsc("OptimistAtomicQueue", params, Type<SPSC::OptimistAtomicQueue>{});
            time_throughput_mpmc("OptimistAtomicQueue", params, Type<MPMC::OptimistAtomicQueue>{}, 2);
        }

        if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_b())) {
            if(ATOMIC_QUEUE_LIKELY(!params->options.no_spsc()))
                time_throughput_spsc("AtomicQueueB", params, Type<SPSC::AtomicQueueB>{});
            time_throughput_mpmc("AtomicQueueB", params, Type<MPMC::AtomicQueueB>{}, 2);

            if(ATOMIC_QUEUE_LIKELY(!params->options.no_spsc()))
                time_throughput_spsc("OptimistAtomicQueueB", params, Type<SPSC::OptimistAtomicQueueB>{});
            time_throughput_mpmc("OptimistAtomicQueueB", params, Type<MPMC::OptimistAtomicQueueB>{}, 2);
        }
    }

    if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_2())) {
        if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_a())) {
            if(ATOMIC_QUEUE_LIKELY(!params->options.no_spsc()))
                time_throughput_spsc("AtomicQueue2", params, Type<SPSC::AtomicQueue2>{});
            time_throughput_mpmc("AtomicQueue2", params, Type<MPMC::AtomicQueue2>{}, 2);

            if(ATOMIC_QUEUE_LIKELY(!params->options.no_spsc()))
                time_throughput_spsc("OptimistAtomicQueue2", params, Type<SPSC::OptimistAtomicQueue2>{});
            time_throughput_mpmc("OptimistAtomicQueue2", params, Type<MPMC::OptimistAtomicQueue2>{}, 2);
        }

        if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_b())) {
            if(ATOMIC_QUEUE_LIKELY(!params->options.no_spsc()))
                time_throughput_spsc("AtomicQueueB2", params, Type<SPSC::AtomicQueueB2>{});
            time_throughput_mpmc("AtomicQueueB2", params, Type<MPMC::AtomicQueueB2>{}, 2);

            if(ATOMIC_QUEUE_LIKELY(!params->options.no_spsc()))
                time_throughput_spsc("OptimistAtomicQueueB2", params, Type<SPSC::OptimistAtomicQueueB2>{});
            time_throughput_mpmc("OptimistAtomicQueueB2", params, Type<MPMC::OptimistAtomicQueueB2>{}, 2);
        }
    }

    if(ATOMIC_QUEUE_LIKELY(!params->options.minimal())) {
#if ! ATOMIC_QUEUE_BENCHMARKS_MIN
        time_throughput_spsc("rigtorp::SPSCQueue", params, Type<RetryDecorator<CapacityArgAdaptor<RigtorpSpScAdapter<unsigned>, C>>>{});
        time_throughput_spsc("Optimist rigtorp::SPSCQueue", params, Type<CapacityArgAdaptor<RigtorpSpScAdapter<unsigned>, C>>{});

        time_throughput_spsc("moodycamel::ReaderWriterQueue", params, Type<MoodyCamelReaderWriterQueue<unsigned, C>>{});
        time_throughput_mpmc("moodycamel::ConcurrentQueue", params, Type<MoodyCamelQueue<unsigned, C>>{});

        time_throughput_mpmc("tbb::concurrent_bounded_queue", params, Type<TbbAdapter<tbb::concurrent_bounded_queue<unsigned>, C>>{});

        time_throughput_mpmc("xenium::michael_scott_queue", params,
            Type<XeniumQueueAdapter<xenium::michael_scott_queue<unsigned, xenium::policy::reclaimer<Reclaimer>>>>{});
        time_throughput_mpmc("xenium::ramalhete_queue", params,
            Type<XeniumQueueAdapter<xenium::ramalhete_queue<unsigned, xenium::policy::reclaimer<Reclaimer>>>>{});
        time_throughput_mpmc("xenium::vyukov_bounded_queue", params,
            Type<RetryDecorator<CapacityArgAdaptor<xenium::vyukov_bounded_queue<unsigned>, C>>>{});
#endif // ATOMIC_QUEUE_BENCHMARKS_MIN

        unsigned constexpr BLQ_C_MAX = 0x10000 - 2;
        unsigned constexpr BLQ_C = min_value(C, BLQ_C_MAX);
        time_throughput_mpmc("boost::lockfree::queue", params,
            Type<BoostQueueAdapter<boost::lockfree::queue<unsigned, BoostAllocator, boost::lockfree::capacity<BLQ_C>>>>{});
        time_throughput_mpmc("std::mutex", params, Type<RetryDecorator<AtomicQueueMutex<unsigned, C, std::mutex>>>{});

#if ! ATOMIC_QUEUE_BENCHMARKS_MIN
        time_throughput_mpmc("pthread_spinlock", params, Type<RetryDecorator<AtomicQueueSpinlock<unsigned, C>>>{});
        time_throughput_mpmc("tbb::spin_mutex", params, Type<RetryDecorator<AtomicQueueMutex<unsigned, C, tbb::spin_mutex>>>{});
#endif // ATOMIC_QUEUE_BENCHMARKS_MIN
        // time_throughput_mpmc("TicketSpinlock", params, Type<RetryDecorator<AtomicQueueMutex<unsigned, C, TicketSpinlock>>>{});
        // run_throughput_mpmc_benchmark("UnfairSpinlock", params, Type<RetryDecorator<AtomicQueueMutex<unsigned, C, UnfairSpinlock>>>{});
        // run_throughput_mpmc_benchmark<RetryDecorator<AtomicQueueSpinlockHle<unsigned, C>>>("SpinlockHle");
        // run_throughput_mpmc_benchmark("adaptive_mutex", params, Type<RetryDecorator<AtomicQueueMutex<unsigned, C, AdaptiveMutex>>>{});
        // run_throughput_mpmc_benchmark("tbb::speculative_spin_mutex", params,
        //                               Type<RetryDecorator<AtomicQueueMutex<unsigned, C, tbb::speculative_spin_mutex>>>{});
    }

    std::puts("\n");
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class Queue>
ATOMIC_QUEUE_NOINLINE void ping_pong_receiver(SharedState* ctx0, ThreadState* thread0) {
#if ATOMIC_QUEUE_FULL_THROTTLE
    // Vacate the most desirable i386 registers with the shortest instruction encoding for more frequently accessed objects.
    // Move these rarely accessed objects into callee-saved [r12,15] registers, which often require 1-byte longer instruction encoding
    register auto* ctx asm("r14") = ctx0;
    register auto* thread asm("r15") = thread0;
    asm("":"+r"(ctx), "+r"(thread));
#else
    auto* ctx = ctx0;
    auto* thread = thread0;
#endif

    // C++ strict-aliasing rules assume that q1 and q2 may alias. Specify explicitly these pointers never alias.
    Queue* ATOMIC_QUEUE_RESTRICT q1 = static_cast<Queue*>(ctx->queue0);
    Queue* ATOMIC_QUEUE_RESTRICT q2 = static_cast<Queue*>(ctx->queue1);

    [[maybe_unused]] region_guard_t<Queue> guard;
    ConsumerOf<Queue> consumer_q1{*q1};
    ProducerOf<Queue> producer_q2{*q2};

    ctx->barrier.countdown();
    thread->times.set(0);

    unsigned n;
    do {
        n = consumer_q1.pop(*q1) - 1;
        producer_q2.push(*q2, n);
    } while(ATOMIC_QUEUE_LIKELY(n > 1));

    thread->times.set(1);
}

template<class Queue>
ATOMIC_QUEUE_NOINLINE void ping_pong_sender(SharedState* ctx0, ThreadState* thread0) {
#if ATOMIC_QUEUE_FULL_THROTTLE
    // Vacate the most desirable i386 registers with the shortest instruction encoding for more frequently accessed objects.
    // Move these rarely accessed objects into callee-saved [r12,15] registers, which often require 1-byte longer instruction encoding
    register auto* ctx asm("r14") = ctx0;
    register auto* thread asm("r15") = thread0;
    asm("":"+r"(ctx), "+r"(thread));
#else
    auto* ctx = ctx0;
    auto* thread = thread0;
#endif

    // C++ strict-aliasing rules assume that q1 and q2 may alias. Specify explicitly these pointers never alias.
    Queue* ATOMIC_QUEUE_RESTRICT q1 = static_cast<Queue*>(ctx->queue0);
    Queue* ATOMIC_QUEUE_RESTRICT q2 = static_cast<Queue*>(ctx->queue1);

    [[maybe_unused]] region_guard_t<Queue> guard;
    ProducerOf<Queue> producer_q1{*q1};
    ConsumerOf<Queue> consumer_q2{*q2};
    unsigned n = ctx->n_producer_msg;

    ctx->barrier.countdown();
    thread->times.set(0);

    do {
        producer_q1.push(*q1, n);
        n = consumer_q2.pop(*q2);
    } while(ATOMIC_QUEUE_LIKELY(n-- > 1));

    thread->times.set(1);
}

template<class Queue>
ATOMIC_QUEUE_INLINE cycles_t time_ping_pong_once(Params const* params, unsigned const (&cpus)[2]) {
    auto ctx = HugePages::instance->create_unique_ptr<SharedState2>(params, cpus);
    auto sender0 = ctx->use_this_thread(); // This thread#0 is the sender.

    ContextOf<Queue> const queue_ctx{1, 1};
    auto q1 = HugePages::instance->create_unique_ptr<Queue>(queue_ctx);
    auto q2 = HugePages::instance->create_unique_ptr<Queue>(queue_ctx);
    ctx->queue0 = q1.get();
    ctx->queue1 = q2.get();

    ctx->create_thread(ping_pong_receiver<Queue>);
    ping_pong_sender<Queue>(ctx.get(), sender0);
    ctx->join();

    return ctx->total_time();
}

template<class Queue>
ATOMIC_QUEUE_NOINLINE void time_ping_pong(char const* name, Params const* params) {
    // Select the best times of RUNS runs.
    cycles_t n_cycles_best = CYCLES_MAX;

    // Ping-pong between the first available CPU and every othery next power-of-2 to find its SMT sibling, if any.
    auto& hw_thread_ids = params->hw_thread_ids;
    unsigned const n_cpus = hw_thread_ids.size();
    for(unsigned cpu2 = 1; cpu2 < n_cpus; cpu2 *= 2) {
        unsigned const cpus[2] = {hw_thread_ids[0], hw_thread_ids[cpu2]};
        for(unsigned run = RUNS; run--; HugePages::instance->check_huge_pages_leaks(name)) {
            auto n_cycles = time_ping_pong_once<Queue>(params, cpus);
            n_cycles_best = min_value(n_cycles_best, n_cycles);
        }
    }

    auto sec_round_trip = to_seconds(n_cycles_best * 2) / params->n_msg;
    printf("%32s: %.9f sec/round-trip\n", name, sec_round_trip);
}

void run_ping_pong_benchmarks(Params const* params) {
    printf("---- Running ping-pong benchmarks with 2 CPUs, %'d messages, best of %d runs (lower is better) ----\n", params->n_msg, RUNS);

    // This benchmark doesn't require queue capacity greater than 1, however, capacity of 1 elides
    // some instructions completely because of (x % 1) is always 0. Use something greater than 1 to
    // preclude aggressive optimizations.
    constexpr unsigned C = 8; // Capacity.

    // The reference.
    time_ping_pong<BoostSpScAdapter<boost::lockfree::spsc_queue<unsigned, boost::lockfree::capacity<C>>>>(
        "boost::lockfree::spsc_queue", params);

    using SPSC = QueueTypes<C, true, true, true>;

    if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_1())) {
        if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_a())) {
            time_ping_pong<SPSC::AtomicQueue>("AtomicQueue", params);
            time_ping_pong<SPSC::OptimistAtomicQueue>("OptimistAtomicQueue", params);
        }

        if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_b())) {
            time_ping_pong<SPSC::AtomicQueueB>("AtomicQueueB", params);
            time_ping_pong<SPSC::OptimistAtomicQueueB>("OptimistAtomicQueueB", params);
        }
    }

    if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_2())) {
        if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_a())) {
            time_ping_pong<SPSC::AtomicQueue2>("AtomicQueue2", params);
            time_ping_pong<SPSC::OptimistAtomicQueue2>("OptimistAtomicQueue2", params);
        }

        if(ATOMIC_QUEUE_LIKELY(!params->options.no_variant_b())) {
            time_ping_pong<SPSC::AtomicQueueB2>("AtomicQueueB2", params);
            time_ping_pong<SPSC::OptimistAtomicQueueB2>("OptimistAtomicQueueB2", params);
        }
    }

    if(ATOMIC_QUEUE_LIKELY(!params->options.minimal())) {
#if ! ATOMIC_QUEUE_BENCHMARKS_MIN
        time_ping_pong<RetryDecorator<CapacityArgAdaptor<RigtorpSpScAdapter<unsigned>, C>>>("rigtorp::SPSCQueue", params);
        time_ping_pong<CapacityArgAdaptor<RigtorpSpScAdapter<unsigned>, C>>("Optimist rigtorp::SPSCQueue", params);

        time_ping_pong<MoodyCamelReaderWriterQueue<unsigned, C>>("moodycamel::ReaderWriterQueue", params);
        time_ping_pong<MoodyCamelQueue<unsigned, C>>("moodycamel::ConcurrentQueue", params);

        time_ping_pong<TbbAdapter<tbb::concurrent_bounded_queue<unsigned>, C>>("tbb::concurrent_bounded_queue", params);

        time_ping_pong<XeniumQueueAdapter<xenium::michael_scott_queue<unsigned, xenium::policy::reclaimer<Reclaimer>>>>("xenium::michael_scott_queue", params);
        time_ping_pong<XeniumQueueAdapter<xenium::ramalhete_queue<unsigned, xenium::policy::reclaimer<Reclaimer>>>>("xenium::ramalhete_queue", params);
        time_ping_pong<RetryDecorator<CapacityArgAdaptor<xenium::vyukov_bounded_queue<unsigned>, C>>>("xenium::vyukov_bounded_queue", params);
#endif // ATOMIC_QUEUE_BENCHMARKS_MIN

        time_ping_pong<BoostQueueAdapter<boost::lockfree::queue<unsigned, BoostAllocator, boost::lockfree::capacity<C>>>>(
            "boost::lockfree::queue", params);
        time_ping_pong<RetryDecorator<AtomicQueueMutex<unsigned, C, std::mutex>>>("std::mutex", params);

#if ! ATOMIC_QUEUE_BENCHMARKS_MIN
        time_ping_pong<RetryDecorator<AtomicQueueSpinlock<unsigned, C>>>("pthread_spinlock", params);
        time_ping_pong<RetryDecorator<AtomicQueueMutex<unsigned, C, tbb::spin_mutex>>>("tbb::spin_mutex", params);
#endif // ATOMIC_QUEUE_BENCHMARKS_MIN
        // run_ping_pong_benchmark<RetryDecorator<AtomicQueueMutex<unsigned, C, AdaptiveMutex>>>("adaptive_mutex", params);
        // run_ping_pong_benchmark<RetryDecorator<AtomicQueueMutex<unsigned, C, tbb::speculative_spin_mutex>>>("tbb::speculative_spin_mutex", params);
        // time_ping_pong<RetryDecorator<AtomicQueueMutex<unsigned, C, TicketSpinlock>>>("TicketSpinlock", hp, hw_thread_ids);
        // run_ping_pong_benchmark<RetryDecorator<AtomicQueueMutex<unsigned, C, UnfairSpinlock>>>("UnfairSpinlock", hp, hw_thread_ids);
        // run_ping_pong_benchmark<RetryDecorator<AtomicQueueSpinlockHle<unsigned, C>>>("SpinlockHle");
    }

    std::puts("\n");
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

} // namespace

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

int main() {
    Params params;

    std::setlocale(LC_NUMERIC, ""); // Enable thousand separator, if set in user's locale.

    CpuInfo cpu_info;
    cpu_info.log(clock_name);
#if ATOMIC_QUEUE_RDTSC
    TSC_TO_SECONDS *= cpu_info.ghz;
#endif
    if(cpu_info.cores.size() < 2)
        throw std::runtime_error("A CPU with at least 2 hardware threads is required.");

    params.hw_thread_ids = cpu_info.hw_thread_ids(); // Sorted by hw_thread_id.
    set_thread_affinity(params.hw_thread_ids[0]); // Pin the main thread#0 to CPU#0 prior to allocating memory.

    size_t constexpr MB = 1024 * 1024;
    HugePages hp(HugePages::PAGE_1GB, 32 * MB); // Try allocating a 1GB huge page to minimize TLB misses.
    HugePages::instance = &hp;

    if(!params.options.no_ping_pong())
        run_ping_pong_benchmarks(&params);

    if(!params.options.no_throughput())
        run_throughput_benchmarks(&params);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
