/* -*- mode: c++; c-basic-offset: 4; indent-tabs-mode: nil; tab-width: 4 -*- */
#ifndef ATOMIC_QUEUE_ATOMIC_QUEUE_H_INCLUDED
#define ATOMIC_QUEUE_ATOMIC_QUEUE_H_INCLUDED

// Copyright (c) 2019 Maxim Egorushkin. MIT License. See the full licence in file LICENSE.

#include "defs.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

namespace atomic_queue {


////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

namespace details {

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

using u32 = std::uint32_t;
using u64 = std::uint64_t;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<size_t elements_per_cache_line> struct GetCacheLineIndexBits { static int constexpr value = 0; };
template<> struct GetCacheLineIndexBits<256> { static int constexpr value = 8; };
template<> struct GetCacheLineIndexBits<128> { static int constexpr value = 7; };
template<> struct GetCacheLineIndexBits< 64> { static int constexpr value = 6; };
template<> struct GetCacheLineIndexBits< 32> { static int constexpr value = 5; };
template<> struct GetCacheLineIndexBits< 16> { static int constexpr value = 4; };
template<> struct GetCacheLineIndexBits<  8> { static int constexpr value = 3; };
template<> struct GetCacheLineIndexBits<  4> { static int constexpr value = 2; };
template<> struct GetCacheLineIndexBits<  2> { static int constexpr value = 1; };

template<bool minimize_contention, unsigned array_size, size_t elements_per_cache_line>
struct GetIndexShuffleBits {
    static int constexpr bits = GetCacheLineIndexBits<elements_per_cache_line>::value;
    static unsigned constexpr min_size = 1u << (bits * 2);
    static int constexpr value = array_size < min_size ? 0 : bits;
};

template<unsigned array_size, size_t elements_per_cache_line>
struct GetIndexShuffleBits<false, array_size, elements_per_cache_line> {
    static int constexpr value = 0;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Multiple writers/readers contend on the same cache line when storing/loading elements atxs
// subsequent indexes, aka false sharing. For power of 2 ring buffer size it is possible to re-map
// the index in such a way that each subsequent element resides on another cache line, which
// minimizes contention. This is done by swapping the lowest order N bits (which are the index of
// the element within the cache line) with the next N bits (which are the index of the cache line)
// of the element index.

template<unsigned N_BITS>
struct IndexBits {
    enum : unsigned {
        mask_elem_idx = ~(~0u << N_BITS),
        mask_line_idx = mask_elem_idx << N_BITS,
        mask_hi = ~0u << (2 * N_BITS),
        count = N_BITS,
        count2 = N_BITS << 8 | N_BITS,
    };
};

struct RemapXor {
    // Each step depends on the previous, a serial chain of ~6 instructions, ~6 cycles.
    template<class B>
    ATOMIC_QUEUE_SINLINE constexpr unsigned remap(unsigned idx, B) noexcept {
        unsigned const mix{(idx ^ (idx >> B::count)) & B::mask_elem_idx};
        return idx ^ mix ^ (mix << B::count);
    }

    template<class B>
    ATOMIC_QUEUE_SINLINE constexpr unsigned remap(unsigned idx, unsigned size, B b) noexcept {
        return remap(idx & (size - 1), b);
    }
};

struct RemapAnd {
    // Faster index remapping with independent parallel computations of index components.
    // The shifts and ands dispatch in parallel, ~8 instructions, ~4 cycles.
    // At least +1% faster throughput benchmark relative to RemapXor.
    template<class B>
    ATOMIC_QUEUE_SINLINE constexpr unsigned remap(unsigned idx, unsigned size, B) noexcept {
        return
            ((idx >> B::count) & B::mask_elem_idx) |
            ((idx & B::mask_elem_idx) << B::count) |
            (idx & (B::mask_hi & (size - 1)));
    }

    template<class B>
    ATOMIC_QUEUE_SINLINE constexpr unsigned remap(unsigned idx, B b) noexcept {
        return remap(idx, 0, b);
    }
};

#ifdef __BMI__
struct RemapBmi {
    // Shorter and faster machine code for swapping bits with BMI instructions, if available.
    // BMI1 (and, bextr, mov + and) dispatch in parallel, 7 instructions, ~3 cycles.
    // BMI2 (and, bextr, bzhi) dispatch in parallel, 6 instructions, ~3 cycles.
    // At least +1.5% faster throughput benchmark relative to RemapXor.
    template<class B>
    ATOMIC_QUEUE_SINLINE unsigned remap(unsigned idx, unsigned size, B) noexcept {
        static_assert(ATOMIC_QUEUE_FULL_THROTTLE == 1, "Unexpected ATOMIC_QUEUE_FULL_THROTTLE value.");
        unsigned nn  = B::count2;
        ATOMIC_QUEUE_REG(nn); // Disable constant propagation for nn to prevent the compiler from transforming the following code.

#ifdef __BMI2__
        unsigned new_line_idx = _bzhi_u32(idx, nn) << B::count; // BMI2 bzhi supersedes mov + and.
        // unsigned new_line_idx = (idx << nn) & B::mask_line_idx; // BMI2 shlx supersedes mov + shl.
        unsigned new_elem_idx = __bextr_u32(idx, nn); // BMI1 bextr supersedes mov + shr + and.
#else
        unsigned new_elem_idx = __bextr_u32(idx, nn); // BMI1 bextr supersedes mov + shr + and.
        unsigned new_line_idx = (idx & B::mask_elem_idx) << B::count;
#endif

        new_elem_idx |= idx & (B::mask_hi & (size - 1));
        ATOMIC_QUEUE_ORDER(new_elem_idx, new_line_idx); // Do not commute the arguments of the adjacent two or instructions.
        return new_elem_idx | new_line_idx; // Or with new_line_idx last.
    }

    template<class B>
    ATOMIC_QUEUE_SINLINE unsigned remap(unsigned idx, B b) noexcept {
        return remap(idx, 0, b);
    }
};
#endif // __BMI__

template<class Remap>
struct Remap0 : Remap {
    using Remap::remap;

    ATOMIC_QUEUE_SINLINE constexpr unsigned remap(unsigned idx, IndexBits<0>) noexcept {
        return idx;
    }

    template<class B, class... A>
    ATOMIC_QUEUE_INLINE auto operator()(B bits, A... a) const noexcept {
        return this->remap(a..., bits);
    }
};

#ifdef ATOMIC_QUEUE_REMAP
// Defining ATOMIC_QUEUE_REMAP overrides the default remapper.
using Remap = Remap0<ATOMIC_QUEUE_REMAP>;
#elif defined(__BMI__)
using Remap = Remap0<RemapBmi>;
#else
using Remap = Remap0<RemapAnd>;
#endif

// For when size is a compile-time constant.
template<unsigned N_BITS>
ATOMIC_QUEUE_SINLINE constexpr unsigned remap(u32 idx, unsigned size, IndexBits<N_BITS> b) noexcept { return Remap::remap(idx, size, b); }
ATOMIC_QUEUE_SINLINE constexpr unsigned remap(u32 idx, unsigned size, IndexBits<0>) noexcept { return idx % size; }
ATOMIC_QUEUE_SINLINE constexpr unsigned remap(u64 idx, unsigned size, IndexBits<0>) noexcept { return idx % size; }

// For power-of-2 size only, when size is not a compile-time constant.
template<unsigned N_BITS>
ATOMIC_QUEUE_SINLINE constexpr unsigned remap2(u32 idx, unsigned size, IndexBits<N_BITS> b) noexcept { return Remap::remap(idx, size, b); }
ATOMIC_QUEUE_SINLINE constexpr unsigned remap2(u32 idx, unsigned size, IndexBits<0>) noexcept { return idx & (size - 1); }
ATOMIC_QUEUE_SINLINE constexpr unsigned remap2(u64 idx, unsigned size, IndexBits<0>) noexcept { return idx & (size - 1); }
template<unsigned N_BITS>      unsigned remap2(u64 idx, unsigned size, IndexBits<N_BITS> b) = delete;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Implement a "bit-twiddling hack" for finding the next power of 2 in either 32 bits or 64 bits
// in C++11 compatible constexpr functions. The library no longer maintains C++11 compatibility.

// "Runtime" version for 32 bits
// --a;
// a |= a >> 1;
// a |= a >> 2;
// a |= a >> 4;
// a |= a >> 8;
// a |= a >> 16;
// ++a;

template<class T>
ATOMIC_QUEUE_SINLINE constexpr T decrement(T x) noexcept {
    return x - 1;
}

template<class T>
ATOMIC_QUEUE_SINLINE constexpr T increment(T x) noexcept {
    return x + 1;
}

template<class T>
ATOMIC_QUEUE_SINLINE constexpr T or_equal(T x, unsigned u) noexcept {
    return x | x >> u;
}

template<class T, class... Args>
ATOMIC_QUEUE_SINLINE constexpr T or_equal(T x, unsigned u, Args... rest) noexcept {
    return or_equal(or_equal(x, u), rest...);
}

ATOMIC_QUEUE_SINLINE constexpr u32 round_up_to_power_of_2(u32 a) noexcept {
    return increment(or_equal(decrement(a), 1, 2, 4, 8, 16));
}

ATOMIC_QUEUE_SINLINE constexpr u64 round_up_to_power_of_2(u64 a) noexcept {
    return increment(or_equal(decrement(a), 1, 2, 4, 8, 16, 32));
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class T>
ATOMIC_QUEUE_SINLINE constexpr void static_assert_lock_free() noexcept {
#if __cpp_lib_atomic_is_always_lock_free // Better compile-time error message requires C++17.
    static_assert(std::atomic<T>::is_always_lock_free, "Queue element type T is not atomic. Use AtomicQueue2/AtomicQueueB2 for such element types.");
#endif
}

template<class T>
ATOMIC_QUEUE_SINLINE constexpr T nil() noexcept {
    static_assert_lock_free<T>();
    return {};
}

template<class T>
ATOMIC_QUEUE_SINLINE void assert_lock_free(T NIL) noexcept {
    static_assert_lock_free<T>();
    assert(std::atomic<T>{NIL}.is_lock_free());
    static_cast<void>(NIL); // Mark NIL as used.
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

enum : unsigned {
    CAPACITY_MIN = 1,
    CAPACITY_MAX = ~0u >> 1, // Must be non-negative when treated as signed.
};

ATOMIC_QUEUE_SINLINE unsigned assert_valid_capacity(unsigned capacity) noexcept {
    assert(capacity >= CAPACITY_MIN);
    assert(capacity <= CAPACITY_MAX);
    return capacity;
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class T>
ATOMIC_QUEUE_SINLINE void destroy_n(T* ATOMIC_QUEUE_RESTRICT p, unsigned n) noexcept {
    while(n--) // Destroy in reverse order.
        p[n].~T();
}

template<class T>
ATOMIC_QUEUE_SINLINE void swap_relaxed(std::atomic<T>& a, std::atomic<T>& b) noexcept {
    auto a2 = a.load(X);
    a.store(b.load(X), X);
    b.store(a2, X);
}

template<class T>
ATOMIC_QUEUE_SINLINE void copy_relaxed(std::atomic<T>& a, std::atomic<T> const& b) noexcept {
    a.store(b.load(X), X);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

struct RollbackState {
    void* that;
    unsigned n_constructed = 0;

    // C++20 requires this constructor.
    ATOMIC_QUEUE_INLINE constexpr RollbackState(void* that) noexcept
        : that(that)
    {}

    // Non-copyable and non-movable.
    RollbackState& operator=(RollbackState const&) = delete;
    RollbackState(RollbackState const&) = delete;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

} // namespace details

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

using State = unsigned char;
using AtomicState = std::atomic<State>;

enum StateE : State {
    EMPTY,
    STORED = 1,
    STORING = 2,
    LOADING = 4
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class Derived> class AtomicQueueCommon;

template<
    class T,
    unsigned CAPACITY,
    T NIL = details::nil<T>(),
    bool MINIMIZE_CONTENTION = true,
    bool MAXIMIZE_THROUGHPUT = true,
    bool TOTAL_ORDER = false,
    bool SPSC = false
> class AtomicQueue;

template<
    class T,
    unsigned CAPACITY,
    bool MINIMIZE_CONTENTION = true,
    bool MAXIMIZE_THROUGHPUT = true,
    bool TOTAL_ORDER = false,
    bool SPSC = false
> class AtomicQueue2;

template<
    class T,
    class A = std::allocator<T>,
    T NIL = details::nil<T>(),
    bool MAXIMIZE_THROUGHPUT = true,
    bool TOTAL_ORDER = false,
    bool SPSC = false
> class AtomicQueueB;

template<
    class T,
    class A = std::allocator<T>,
    bool MAXIMIZE_THROUGHPUT = true,
    bool TOTAL_ORDER = false,
    bool SPSC = false
> class AtomicQueueB2;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

namespace details {

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// The ring-buffer array index is the push/pop counter modulo the array size. A 32-bit counter wraps around at 2^32, which
// keeps the array index sequence continuous only when the array size is a power of 2. Otherwise, the array indexes before
// and after the wraparound collide, e.g. (2^32 - 1) % 3 == 0 % 3 == 0. Non-power-of-2 sizes use 64-bit counters instead,
// which do not wrap around in practice.

template<unsigned SIZE, bool MINIMIZE_CONTENTION, bool use_uint32_counter = MINIMIZE_CONTENTION || !(SIZE & (SIZE - 1))>
struct GetCounterType : Type<unsigned> {};

template<unsigned SIZE, bool MINIMIZE_CONTENTION>
struct GetCounterType<SIZE, MINIMIZE_CONTENTION, false> : Type<u64> {};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class>
struct CounterType : Type<unsigned> {};

template<
    class T,
    unsigned CAPACITY,
    T NIL,
    bool MINIMIZE_CONTENTION,
    bool MAXIMIZE_THROUGHPUT,
    bool TOTAL_ORDER,
    bool SPSC
>
struct CounterType<AtomicQueue<T, CAPACITY, NIL, MINIMIZE_CONTENTION, MAXIMIZE_THROUGHPUT, TOTAL_ORDER, SPSC>>
    : GetCounterType<CAPACITY, MINIMIZE_CONTENTION> {};

template<
    class T,
    unsigned CAPACITY,
    bool MINIMIZE_CONTENTION,
    bool MAXIMIZE_THROUGHPUT,
    bool TOTAL_ORDER,
    bool SPSC
>
struct CounterType<AtomicQueue2<T, CAPACITY, MINIMIZE_CONTENTION, MAXIMIZE_THROUGHPUT, TOTAL_ORDER, SPSC>>
    : GetCounterType<CAPACITY, MINIMIZE_CONTENTION> {};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Thread-owned peer index cache for try_push/try_pop. Stores the lower bound of the cached valid index window
// [cached_, cached_ + cap - 1] mod 2^W (beg for producers, end - cap for consumers), initialized from the queue's
// current peer counter by AtomicQueueCommon::producer_cache()/consumer_cache().
template<class Counter, bool IS_PUSH>
class IndexCache {
    Counter cached_;

    template<class> friend class atomic_queue::AtomicQueueCommon;

    ATOMIC_QUEUE_INLINE explicit constexpr IndexCache(Counter cached) noexcept
        : cached_(cached)
    {}

    template<class Derived>
    ATOMIC_QUEUE_INLINE bool try_reserve_(AtomicQueueCommon<Derived>& q, Counter& own) noexcept {
        auto& own_counter = IS_PUSH ? q.end_ : q.beg_;
        auto const& peer_counter = IS_PUSH ? q.beg_ : q.end_;
        own = own_counter.load(X);
        auto const cap = q.capacity();
        for(;;) {
            if(ATOMIC_QUEUE_UNLIKELY(own - cached_ >= cap)) {
                auto const peer = peer_counter.load(X);
                if(ATOMIC_QUEUE_UNLIKELY(IS_PUSH ? as_signed(own - peer) >= as_signed(cap) : as_signed(peer - own) <= 0))
                    return false;
                cached_ = IS_PUSH ? peer : peer - cap;
            }
            if(q.is_spsc()) {
                own_counter.store(own + 1, X);
                return true;
            }
            if(ATOMIC_QUEUE_LIKELY(own_counter.compare_exchange_weak(own, own + 1, X, X))) // This loop is not FIFO.
                return true;
        }
    }

public:
    template<
        class Derived,
        class T,
        bool P = IS_PUSH,
        typename std::enable_if<P && std::is_same<Counter, typename CounterType<Derived>::type>::value, int>::type = 0
    >
    ATOMIC_QUEUE_NODISCARD
    ATOMIC_QUEUE_INLINE bool try_push(AtomicQueueCommon<Derived>& q, T&& element) noexcept {
        Counter end;
        if(ATOMIC_QUEUE_UNLIKELY(!try_reserve_(q, end)))
            return false;
        q.do_push(std::forward<T>(element), end);
        return true;
    }

    template<
        class Derived,
        class T,
        bool P = IS_PUSH,
        typename std::enable_if<!P && std::is_same<Counter, typename CounterType<Derived>::type>::value, int>::type = 0
    >
    ATOMIC_QUEUE_NODISCARD
    ATOMIC_QUEUE_INLINE bool try_pop(AtomicQueueCommon<Derived>& q, T& element) noexcept {
        Counter beg;
        if(ATOMIC_QUEUE_UNLIKELY(!try_reserve_(q, beg)))
            return false;
        element = q.do_pop(beg);
        return true;
    }
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

} // details

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class Counter> using ProducerCache = details::IndexCache<Counter, true>;
template<class Counter> using ConsumerCache = details::IndexCache<Counter, false>;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class Derived>
class AtomicQueueCommon {
    template<class, bool> friend class details::IndexCache;

    ATOMIC_QUEUE_INLINE constexpr auto& downcast() noexcept { return static_cast<Derived&>(*this); }
    ATOMIC_QUEUE_INLINE constexpr auto& downcast() const noexcept { return static_cast<Derived const&>(*this); }

protected:
    using Counter = typename details::CounterType<Derived>::type;

    // Put these on different cache lines to avoid false sharing between readers and writers.
    alignas(CACHE_LINE_SIZE) std::atomic<Counter> end_{}; // One past the latest queue element to push into.
    alignas(CACHE_LINE_SIZE) std::atomic<Counter> beg_{}; // The oldest queue element to pop from.

    // The special member functions are not thread-safe.

    AtomicQueueCommon() noexcept {
        assert(is_suitably_aligned(&downcast())); // Storage must be suitably aligned for the derived Queue object.
    }

    AtomicQueueCommon(AtomicQueueCommon const& b) noexcept
        : end_(b.end_.load(X))
        , beg_(b.beg_.load(X))
    {
        assert(is_suitably_aligned(&downcast())); // Storage must be suitably aligned for the derived Queue object.
    }

    AtomicQueueCommon& operator=(AtomicQueueCommon const& b) noexcept {
        details::copy_relaxed(end_, b.end_);
        details::copy_relaxed(beg_, b.beg_);
        return *this;
    }

    // Relatively semi-special swap is not thread-safe either.
    void swap(AtomicQueueCommon& b) noexcept {
        details::swap_relaxed(end_, b.end_);
        details::swap_relaxed(beg_, b.beg_);
    }

    template<class T>
    ATOMIC_QUEUE_SINLINE T do_pop(std::atomic<T>* ATOMIC_QUEUE_RESTRICT elements, unsigned idx) noexcept {
        constexpr T NIL = Derived::nil_;
        T element;
        auto& q_element = elements[idx];

        if(Derived::spsc_) {
            for(;;) {
                element = q_element.load(A);
                if(ATOMIC_QUEUE_LIKELY(element != NIL))
                    break;
                if(Derived::maximize_throughput_)
                    spin_loop_pause();
            }
            q_element.store(NIL, R);
        }
        else {
            for(;;) {
                element = q_element.exchange(NIL, AR); // (2) The store to wait for.
                if(ATOMIC_QUEUE_LIKELY(element != NIL))
                    break;
                // Do speculative loads while busy-waiting to avoid broadcasting RFO messages.
                do
                    spin_loop_pause();
                while(ATOMIC_QUEUE_UNLIKELY(Derived::maximize_throughput_ && q_element.load(X) == NIL));
            }
        }
        return element;
    }

    template<class T>
    ATOMIC_QUEUE_SINLINE void do_push(T element, std::atomic<T>* ATOMIC_QUEUE_RESTRICT elements, unsigned idx) noexcept {
        constexpr T NIL = Derived::nil_;
        assert(element != NIL);
        auto& q_element = elements[idx];

        if(Derived::spsc_) {
            while(ATOMIC_QUEUE_UNLIKELY(q_element.load(A) != NIL)) // Hint the branch as not taken when the queue is not full.
                if(Derived::maximize_throughput_)
                    spin_loop_pause();
            q_element.store(element, R);
        }
        else {
            T expected;
            while(ATOMIC_QUEUE_UNLIKELY(!q_element.compare_exchange_weak((expected = NIL), element, AR, X))) // Hint the branch as not taken when the queue is not full.
                do // Do speculative loads while busy-waiting to avoid broadcasting RFO messages.
                    spin_loop_pause(); // (1) Wait for store (2) to complete.
                while(ATOMIC_QUEUE_UNLIKELY(Derived::maximize_throughput_ && q_element.load(X) != NIL));
        }
    }

    template<class T>
    ATOMIC_QUEUE_SINLINE T do_pop(std::atomic<State>* ATOMIC_QUEUE_RESTRICT states, T* ATOMIC_QUEUE_RESTRICT elements, unsigned idx) noexcept {
        auto& state = states[idx];

        if(Derived::spsc_) {
            while(ATOMIC_QUEUE_UNLIKELY(state.load(A) != STORED)) // Hint the branch as not taken when the queue is not empty.
                if(Derived::maximize_throughput_)
                    spin_loop_pause();
        }
        else {
            State expected, desired = LOADING;
            ATOMIC_QUEUE_LEAN_REG(desired);
            while(ATOMIC_QUEUE_UNLIKELY(!state.compare_exchange_weak((expected = STORED), desired, A, X))) { // Hint the branch as not taken when the queue is not empty.
                do // Do speculative loads while busy-waiting to avoid broadcasting RFO messages.
                    spin_loop_pause();
                while(ATOMIC_QUEUE_UNLIKELY(Derived::maximize_throughput_ && state.load(X) != STORED));
                ATOMIC_QUEUE_LEAN_REG(desired);
            }
        }

        T element{std::move(elements[idx])};
        state.store(EMPTY, R);
        return element;
    }

    template<class U, class T>
    ATOMIC_QUEUE_SINLINE void do_push(U&& element, std::atomic<State>* ATOMIC_QUEUE_RESTRICT states, T* ATOMIC_QUEUE_RESTRICT elements, unsigned idx) noexcept {
        auto& state = states[idx];

        if(Derived::spsc_) {
            while(ATOMIC_QUEUE_UNLIKELY(state.load(A) != EMPTY)) // Hint the branch as not taken when the queue is not full.
                if(Derived::maximize_throughput_)
                    spin_loop_pause();
        }
        else {
            State expected, desired = STORING;
            ATOMIC_QUEUE_LEAN_REG(desired);
            while(ATOMIC_QUEUE_UNLIKELY(!state.compare_exchange_weak((expected = EMPTY), desired, A, X))) {// Hint the branch as not taken when the queue is not full.
                do // Do speculative loads while busy-waiting to avoid broadcasting RFO messages.
                    spin_loop_pause();
                while(ATOMIC_QUEUE_UNLIKELY(Derived::maximize_throughput_ && state.load(X) != EMPTY));
                ATOMIC_QUEUE_LEAN_REG(desired);
            }
        }

        elements[idx] = std::forward<U>(element);
        state.store(STORED, R);
    }

private:
    template<class T>
    ATOMIC_QUEUE_INLINE void do_push(T&& element, Counter end) noexcept {
        downcast().do_push(std::forward<T>(element), end);
    }

    ATOMIC_QUEUE_INLINE auto do_pop(Counter beg) noexcept {
        return downcast().do_pop(beg);
    }

public:
    using ProducerCache = atomic_queue::ProducerCache<Counter>;
    using ConsumerCache = atomic_queue::ConsumerCache<Counter>;

    ATOMIC_QUEUE_NODISCARD
    ATOMIC_QUEUE_INLINE ProducerCache producer_cache() const noexcept {
        return ProducerCache{beg_.load(X)};
    }

    ATOMIC_QUEUE_NODISCARD
    ATOMIC_QUEUE_INLINE ConsumerCache consumer_cache() const noexcept {
        return ConsumerCache{end_.load(X) - capacity()};
    }

    template<class T>
    ATOMIC_QUEUE_NODISCARD
    ATOMIC_QUEUE_INLINE bool try_push(T&& element) noexcept {
        auto end = end_.load(X);
        if(Derived::spsc_) {
            if(ATOMIC_QUEUE_UNLIKELY(as_signed(end - beg_.load(X)) >= as_signed(capacity())))
                return false;
            end_.store(end + 1, X);
        }
        else {
            do {
                if(ATOMIC_QUEUE_UNLIKELY(as_signed(end - beg_.load(X)) >= as_signed(capacity())))
                    return false;
            } while(ATOMIC_QUEUE_UNLIKELY(!end_.compare_exchange_weak(end, end + 1, X, X))); // This loop is not FIFO.
        }

        downcast().do_push(std::forward<T>(element), end);
        return true;
    }

    template<class T>
    ATOMIC_QUEUE_NODISCARD
    ATOMIC_QUEUE_INLINE bool try_push(T&& element, ProducerCache& cache) noexcept {
        return cache.try_push(*this, std::forward<T>(element));
    }

    template<class T>
    ATOMIC_QUEUE_NODISCARD
    ATOMIC_QUEUE_INLINE bool try_pop(T& element) noexcept {
        auto beg = beg_.load(X);
        if(Derived::spsc_) {
            if(ATOMIC_QUEUE_UNLIKELY(as_signed(end_.load(X) - beg) <= 0))
                return false;
            beg_.store(beg + 1, X);
        }
        else {
            do {
                if(ATOMIC_QUEUE_UNLIKELY(as_signed(end_.load(X) - beg) <= 0))
                    return false;
            } while(ATOMIC_QUEUE_UNLIKELY(!beg_.compare_exchange_weak(beg, beg + 1, X, X))); // This loop is not FIFO.
        }

        element = downcast().do_pop(beg);
        return true;
    }

    template<class T>
    ATOMIC_QUEUE_NODISCARD
    ATOMIC_QUEUE_INLINE bool try_pop(T& element, ConsumerCache& cache) noexcept {
        return cache.try_pop(*this, element);
    }

    template<class T>
    ATOMIC_QUEUE_INLINE void push(T&& element) noexcept {
        Counter end;
        if(Derived::spsc_) {
            end = end_.load(X);
            end_.store(end + 1, X);
        }
        else {
            constexpr auto memory_order = Derived::total_order_ ? std::memory_order_seq_cst : std::memory_order_relaxed;
            end = end_.fetch_add(1, memory_order); // FIFO and total order on Intel regardless, as of 2019.
        }
        downcast().do_push(std::forward<T>(element), end);
    }

    ATOMIC_QUEUE_INLINE auto pop() noexcept {
        Counter beg;
        if(Derived::spsc_) {
            beg = beg_.load(X);
            beg_.store(beg + 1, X);
        }
        else {
            constexpr auto memory_order = Derived::total_order_ ? std::memory_order_seq_cst : std::memory_order_relaxed;
            beg = beg_.fetch_add(1, memory_order); // FIFO and total order on Intel regardless, as of 2019.
        }
        return downcast().do_pop(beg);
    }

    ATOMIC_QUEUE_INLINE bool was_empty() const noexcept {
        return !was_size();
    }

    ATOMIC_QUEUE_INLINE bool was_full() const noexcept {
        return was_size() >= capacity();
    }

    ATOMIC_QUEUE_INLINE unsigned was_size() const noexcept {
        // beg_ can be greater than end_ because of consumers doing pop (not try_pop) when the queue is empty.
        unsigned z = 0;
        auto end = end_.load(X);
#if ATOMIC_QUEUE_FULL_THROTTLE
        asm("": "+r"(end), "+r"(z)); // Preclude gcc from using integer xmm registers here.
#endif
        auto size = end - beg_.load(X);
        return as_signed(size) < 0 ? z : size;
    }

    ATOMIC_QUEUE_INLINE unsigned capacity() const noexcept {
        return downcast().capacity_;
    }

    ATOMIC_QUEUE_SINLINE constexpr bool is_spsc() noexcept {
        return Derived::spsc_;
    }

    ATOMIC_QUEUE_SINLINE constexpr unsigned round_up_capacity(unsigned capacity) noexcept {
        return max_value(details::round_up_to_power_of_2(capacity), 1u << (Derived::SHUFFLE_BITS * 2));
    }
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class T, unsigned CAPACITY, T NIL, bool MINIMIZE_CONTENTION, bool MAXIMIZE_THROUGHPUT, bool TOTAL_ORDER, bool SPSC>
class AtomicQueue : public AtomicQueueCommon<AtomicQueue<T, CAPACITY, NIL, MINIMIZE_CONTENTION, MAXIMIZE_THROUGHPUT, TOTAL_ORDER, SPSC>> {
    using Base = AtomicQueueCommon<AtomicQueue>;
    friend Base;
    using typename Base::Counter;

    static_assert(CAPACITY >= details::CAPACITY_MIN, "CAPACITY is too low.");
    static_assert(CAPACITY <= details::CAPACITY_MAX, "CAPACITY is too high.");
    static constexpr unsigned capacity_ = MINIMIZE_CONTENTION ? details::round_up_to_power_of_2(CAPACITY) : CAPACITY;
    static constexpr int SHUFFLE_BITS = details::GetIndexShuffleBits<MINIMIZE_CONTENTION, capacity_, CACHE_LINE_SIZE / sizeof(std::atomic<T>)>::value;
    using B = details::IndexBits<SHUFFLE_BITS>;
    static constexpr bool total_order_ = TOTAL_ORDER;
    static constexpr bool spsc_ = SPSC;
    static constexpr bool maximize_throughput_ = MAXIMIZE_THROUGHPUT;
    static constexpr T nil_ = NIL;

    alignas(CACHE_LINE_SIZE) std::atomic<T> elements_[capacity_];

    ATOMIC_QUEUE_INLINE T do_pop(Counter beg) noexcept {
        auto idx = remap(beg, capacity_, B{});
        return Base::do_pop(elements_, idx);
    }

    ATOMIC_QUEUE_INLINE void do_push(T element, Counter end) noexcept {
        auto idx = remap(end, capacity_, B{});
        Base::do_push(element, elements_, idx);
    }

public:
    using value_type = T;

    AtomicQueue() noexcept {
        details::assert_lock_free(NIL); // Queue element type T is not atomic. Use AtomicQueue2/AtomicQueueB2 for such element types.
        for(auto p = elements_, q = elements_ + capacity_; p != q; ++p)
            p->store(NIL, X);
    }

    AtomicQueue(AtomicQueue const&) = delete;
    AtomicQueue& operator=(AtomicQueue const&) = delete;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class T, unsigned CAPACITY, bool MINIMIZE_CONTENTION, bool MAXIMIZE_THROUGHPUT, bool TOTAL_ORDER, bool SPSC>
class AtomicQueue2 : public AtomicQueueCommon<AtomicQueue2<T, CAPACITY, MINIMIZE_CONTENTION, MAXIMIZE_THROUGHPUT, TOTAL_ORDER, SPSC>> {
    using Base = AtomicQueueCommon<AtomicQueue2>;
    friend Base;
    using typename Base::Counter;

    static_assert(CAPACITY >= details::CAPACITY_MIN, "CAPACITY is too low.");
    static_assert(CAPACITY <= details::CAPACITY_MAX, "CAPACITY is too high.");
    static constexpr unsigned capacity_ = MINIMIZE_CONTENTION ? details::round_up_to_power_of_2(CAPACITY) : CAPACITY;
    static constexpr int SHUFFLE_BITS = details::GetIndexShuffleBits<MINIMIZE_CONTENTION, capacity_, CACHE_LINE_SIZE / sizeof(AtomicState)>::value;
    using B = details::IndexBits<SHUFFLE_BITS>;
    static constexpr bool total_order_ = TOTAL_ORDER;
    static constexpr bool spsc_ = SPSC;
    static constexpr bool maximize_throughput_ = MAXIMIZE_THROUGHPUT;

    alignas(CACHE_LINE_SIZE) AtomicState states_[capacity_] = {};
    alignas(CACHE_LINE_SIZE) T elements_[capacity_] = {};

    ATOMIC_QUEUE_INLINE T do_pop(Counter beg) noexcept {
        auto idx = remap(beg, capacity_, B{});
        return Base::do_pop(states_, elements_, idx);
    }

    template<class U>
    ATOMIC_QUEUE_INLINE void do_push(U&& element, Counter end) noexcept {
        auto idx = remap(end, capacity_, B{});
        Base::do_push(std::forward<U>(element), states_, elements_, idx);
    }

public:
    using value_type = T;

    AtomicQueue2() noexcept = default;
    AtomicQueue2(AtomicQueue2 const&) = delete;
    AtomicQueue2& operator=(AtomicQueue2 const&) = delete;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class T, class A, T NIL, bool MAXIMIZE_THROUGHPUT, bool TOTAL_ORDER, bool SPSC>
class AtomicQueueB : private std::allocator_traits<A>::template rebind_alloc<std::atomic<T>>,
                     public AtomicQueueCommon<AtomicQueueB<T, A, NIL, MAXIMIZE_THROUGHPUT, TOTAL_ORDER, SPSC>> {
    using AllocatorElements = typename std::allocator_traits<A>::template rebind_alloc<std::atomic<T>>;
    using Base = AtomicQueueCommon<AtomicQueueB>;
    friend Base;

    static constexpr bool total_order_ = TOTAL_ORDER;
    static constexpr bool spsc_ = SPSC;
    static constexpr bool maximize_throughput_ = MAXIMIZE_THROUGHPUT;
    static constexpr T nil_ = NIL;

    static constexpr auto ELEMENTS_PER_CACHE_LINE = CACHE_LINE_SIZE / sizeof(std::atomic<T>);
    static_assert(ELEMENTS_PER_CACHE_LINE, "Unexpected ELEMENTS_PER_CACHE_LINE.");

    static constexpr auto SHUFFLE_BITS = details::GetCacheLineIndexBits<ELEMENTS_PER_CACHE_LINE>::value;
    static_assert(SHUFFLE_BITS, "Unexpected SHUFFLE_BITS.");
    using B = details::IndexBits<SHUFFLE_BITS>;

    // AtomicQueueCommon members are stored into by readers and writers.
    // Allocate these immutable members on another cache line which never gets invalidated by stores.
    alignas(CACHE_LINE_SIZE)
    unsigned capacity_;

    // The C++ strict aliasing rules assume that pointers to the same decayed type may alias.
    // The C++ strict aliasing rules assume that pointers to any char type may alias anything and everything.
    // A dynamically allocated array may not alias anything else by construction.
    // Explicitly annotate the circular buffer array pointer as not aliasing anything else with restrict keyword.
    std::atomic<T>* ATOMIC_QUEUE_RESTRICT elements_;

    ATOMIC_QUEUE_INLINE T do_pop(unsigned beg) noexcept {
        auto idx = remap2(beg, capacity_, B{});
        return Base::do_pop(elements_, idx);
    }

    ATOMIC_QUEUE_INLINE void do_push(T element, unsigned end) noexcept {
        auto idx = remap2(end, capacity_, B{});
        Base::do_push(element, elements_, idx);
    }

public:
    using value_type = T;
    using allocator_type = A;

    // The special member functions are not thread-safe.

    AtomicQueueB(unsigned capacity, A const& allocator = A{})
        : AllocatorElements(allocator)
        , capacity_(details::assert_valid_capacity(Base::round_up_capacity(capacity)))
        , elements_(AllocatorElements::allocate(capacity_))
    {
        details::assert_lock_free(NIL); // Queue element type T is not atomic. Use AtomicQueue2/AtomicQueueB2 for such element types.
        assert(get_allocator() == allocator); // The standard requires the original and rebound allocators to manage the same state.
        std::uninitialized_fill_n(elements_, capacity_, NIL);
    }

    AtomicQueueB(AtomicQueueB&& b) noexcept
        : AllocatorElements(static_cast<AllocatorElements&&>(b)) // TODO: This must be noexcept, static_assert that.
        , Base(static_cast<Base&&>(b))
        , capacity_(std::exchange(b.capacity_, 0))
        , elements_(std::exchange(b.elements_, nullptr))
    {}

    AtomicQueueB& operator=(AtomicQueueB&& b) noexcept {
        b.swap(*this);
        return *this;
    }

    ~AtomicQueueB() noexcept {
        // Destruction and deallocation must not throw, despite lacking the noexcept specifier.
        if(ATOMIC_QUEUE_LIKELY(elements_)) {
            details::destroy_n(elements_, capacity_);
            AllocatorElements::deallocate(elements_, capacity_);
        }
    }

    A get_allocator() const noexcept {
        return *this; // The standard requires implicit conversion between rebound allocators.
    }

    void swap(AtomicQueueB& b) noexcept {
        using std::swap;
        swap(static_cast<AllocatorElements&>(*this), static_cast<AllocatorElements&>(b));
        Base::swap(b);
        swap(capacity_, b.capacity_);
        swap(elements_, b.elements_);
    }

    ATOMIC_QUEUE_INLINE friend void swap(AtomicQueueB& a, AtomicQueueB& b) noexcept {
        a.swap(b);
    }
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class T, class A, bool MAXIMIZE_THROUGHPUT, bool TOTAL_ORDER, bool SPSC>
class AtomicQueueB2 : private std::allocator_traits<A>::template rebind_alloc<unsigned char>,
                      public AtomicQueueCommon<AtomicQueueB2<T, A, MAXIMIZE_THROUGHPUT, TOTAL_ORDER, SPSC>> {
    using StorageAllocator = typename std::allocator_traits<A>::template rebind_alloc<unsigned char>;
    using Base = AtomicQueueCommon<AtomicQueueB2>;
    friend Base;

    static constexpr bool total_order_ = TOTAL_ORDER;
    static constexpr bool spsc_ = SPSC;
    static constexpr bool maximize_throughput_ = MAXIMIZE_THROUGHPUT;

    // AtomicQueueCommon members are stored into by readers and writers.
    // Allocate these immutable members on another cache line which never gets invalidated by stores.
    alignas(CACHE_LINE_SIZE)
    unsigned capacity_;

    // The C++ strict aliasing rules assume that pointers to the same decayed type may alias.
    // The C++ strict aliasing rules assume that pointers to any char type may alias anything and everything.
    // A dynamically allocated array may not alias anything else by construction.
    // Explicitly annotate the circular buffer array pointers as not aliasing anything else with restrict keyword.
    AtomicState* ATOMIC_QUEUE_RESTRICT states_ = 0;
    T* ATOMIC_QUEUE_RESTRICT elements_ = 0;

    static constexpr auto STATES_PER_CACHE_LINE = CACHE_LINE_SIZE / sizeof(AtomicState);
    static_assert(STATES_PER_CACHE_LINE, "Unexpected STATES_PER_CACHE_LINE.");

    static constexpr auto SHUFFLE_BITS = details::GetCacheLineIndexBits<STATES_PER_CACHE_LINE>::value;
    static_assert(SHUFFLE_BITS, "Unexpected SHUFFLE_BITS.");
    using B = details::IndexBits<SHUFFLE_BITS>;

    ATOMIC_QUEUE_INLINE T do_pop(unsigned beg) noexcept {
        auto idx = remap2(beg, capacity_, B{});
        return Base::do_pop(states_, elements_, idx);
    }

    template<class U>
    ATOMIC_QUEUE_INLINE void do_push(U&& element, unsigned end) noexcept {
        auto idx = remap2(end, capacity_, B{});
        Base::do_push(std::forward<U>(element), states_, elements_, idx);
    }

    template<class U>
    U* allocate_() {
        U* p = reinterpret_cast<U*>(StorageAllocator::allocate(capacity_ * sizeof(U)));
        assert(is_suitably_aligned(p)); // Allocated storage must be suitably aligned for U.
        return p;
    }

    template<class U>
    void deallocate_(U* p) noexcept {
        // StorageAllocator::deallocate must not throw, despite lacking the noexcept specifier.
        StorageAllocator::deallocate(reinterpret_cast<unsigned char*>(p), capacity_ * sizeof(U));
    }

    void destroy_(unsigned n_constructed) noexcept {
        // Destruction and deallocation must not throw, despite lacking the noexcept specifier.
        if(ATOMIC_QUEUE_LIKELY(elements_)) {
            A a = get_allocator();
            for(auto n = n_constructed; n--;)
                std::allocator_traits<A>::destroy(a, elements_ + n); // Destroy in reverse order.
            deallocate_(elements_);
        }

        if(ATOMIC_QUEUE_LIKELY(states_)) {
            details::destroy_n(states_, capacity_); // Destroy in reverse order.
            deallocate_(states_);
        }
    }

    struct Rollback : details::RollbackState {
        using RollbackState::RollbackState;
        ~Rollback() noexcept {
            if(ATOMIC_QUEUE_UNLIKELY(that))
                static_cast<AtomicQueueB2*>(that)->destroy_(n_constructed);
        }
    };

public:
    using value_type = T;
    using allocator_type = A;

    // The special member functions are not thread-safe.

    AtomicQueueB2(unsigned capacity, A const& allocator = A{})
        : StorageAllocator(allocator)
        , capacity_(details::assert_valid_capacity(Base::round_up_capacity(capacity)))
    {
        A a = get_allocator();
        assert(a == allocator); // The standard requires the original and rebound allocators to manage the same state.

        Rollback rollback{this}; // Strong exception safety: destroy and deallocate on exception.

        states_ = allocate_<AtomicState>();
        std::uninitialized_fill_n(states_, capacity_, EMPTY);

        elements_ = allocate_<T>();
        for(; rollback.n_constructed < capacity_; ++rollback.n_constructed)
            std::allocator_traits<A>::construct(a, elements_ + rollback.n_constructed);

        rollback.that = 0; // No exception was thrown, disable rollback.
    }

    AtomicQueueB2(AtomicQueueB2&& b) noexcept
        : StorageAllocator(static_cast<StorageAllocator&&>(b)) // TODO: This must be noexcept, static_assert that.
        , Base(static_cast<Base&&>(b))
        , capacity_(std::exchange(b.capacity_, 0))
        , states_(std::exchange(b.states_, nullptr))
        , elements_(std::exchange(b.elements_, nullptr))
    {}

    AtomicQueueB2& operator=(AtomicQueueB2&& b) noexcept {
        b.swap(*this);
        return *this;
    }

    ~AtomicQueueB2() noexcept {
        destroy_(capacity_);
    }

    A get_allocator() const noexcept {
        return *this; // The standard requires implicit conversion between rebound allocators.
    }

    void swap(AtomicQueueB2& b) noexcept {
        using std::swap;
        swap(static_cast<StorageAllocator&>(*this), static_cast<StorageAllocator&>(b));
        Base::swap(b);
        swap(capacity_, b.capacity_);
        swap(states_, b.states_);
        swap(elements_, b.elements_);
    }

    ATOMIC_QUEUE_INLINE friend void swap(AtomicQueueB2& a, AtomicQueueB2& b) noexcept {
        a.swap(b);
    }
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

} // namespace atomic_queue

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#endif // ATOMIC_QUEUE_ATOMIC_QUEUE_H_INCLUDED
