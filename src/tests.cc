// Copyright (c) 2019 Maxim Egorushkin. MIT License. See the full licence in file LICENSE.
#include "atomic_queue/atomic_queue.h"
#include "atomic_queue/barrier.h"
#include "benchmarks.h"

#define BOOST_TEST_MODULE atomic_queue
#include <boost/test/unit_test.hpp>
#include <boost/mpl/list.hpp>

#include <bitset>
#include <cstdint>
#include <new>
#include <string>
#include <thread>
#include <type_traits>

#if __has_include(<pthread.h>) // spinlock.h requires POSIX threads.
// According to the POSIX specification, if an implementation supports spinlocks, it must define the macro _POSIX_SPIN_LOCKS
// with a value greater than 0 in <pthread.h>.
#include <pthread.h>
#if _POSIX_SPIN_LOCKS > 0
#include "atomic_queue/spinlock.h"
#include "atomic_queue/atomic_queue_mutex.h"
#define ATOMIC_QUEUE_TEST_MUTEX 1
#define ATOMIC_QUEUE_TEST_SPINLOCK 1
#endif
#endif

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

using namespace ::atomic_queue;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

enum { N_STRESS_MSG = 1'000'000 };
enum { STOP_MSG = -1 };
enum { CAPACITY = 4096 };

using stress_queues = boost::mpl::list<
    AtomicQueue<unsigned, CAPACITY>,
    AtomicQueue2<unsigned, CAPACITY>,
    AtomicQueue<unsigned, CAPACITY, 0u, true, true, false, true>,
    AtomicQueue2<unsigned, CAPACITY, true, true, false, true>,

    CapacityArgAdaptor<AtomicQueueB<unsigned>, CAPACITY>,
    CapacityArgAdaptor<AtomicQueueB2<unsigned>, CAPACITY>,
    CapacityArgAdaptor<AtomicQueueB<unsigned, std::allocator<unsigned>, 0u, true, false, true>, CAPACITY>,
    CapacityArgAdaptor<AtomicQueueB2<unsigned, std::allocator<unsigned>, true, false, true>, CAPACITY>,

    RetryDecorator<AtomicQueue<unsigned, CAPACITY>>,
    RetryDecorator<AtomicQueue2<unsigned, CAPACITY>>,
    RetryDecorator<AtomicQueue<unsigned, CAPACITY, 0u, true, true, false, true>>,
    RetryDecorator<AtomicQueue2<unsigned, CAPACITY, true, true, false, true>>,

    RetryDecorator<CapacityArgAdaptor<AtomicQueueB<unsigned>, CAPACITY>>,
    RetryDecorator<CapacityArgAdaptor<AtomicQueueB2<unsigned>, CAPACITY>>,
    RetryDecorator<CapacityArgAdaptor<AtomicQueueB<unsigned, std::allocator<unsigned>, 0u, true, false, true>, CAPACITY>>,
    RetryDecorator<CapacityArgAdaptor<AtomicQueueB2<unsigned, std::allocator<unsigned>, true, false, true>, CAPACITY>>
>;

// Check that all push'es are ever pop'ed once with multiple producer and multiple consumers.
BOOST_AUTO_TEST_CASE_TEMPLATE(stress, Queue, stress_queues) {
    enum {
        PRODUCERS = Queue::is_spsc() ? 1 : 3,
        CONSUMERS = Queue::is_spsc() ? 1 : 3
    };
    using T = typename Queue::value_type;

    Queue q;
    Barrier2 barrier = {{PRODUCERS + CONSUMERS}};

    std::thread producers[PRODUCERS];
    for(auto& producer : producers)
        producer = std::thread([&q, &barrier]() {
            barrier.countdown();
            for(T n = N_STRESS_MSG; n; --n)
                q.push(n);
        });

    uint64_t results[CONSUMERS];
    std::thread consumers[CONSUMERS];
    for(auto& consumer : consumers)
        consumer = std::thread([&q, &barrier, &r = results[&consumer - consumers]]() {
            barrier.countdown();
            uint64_t result = 0;
            for(T n; (n = q.pop()) != static_cast<T>(STOP_MSG);)
                result += n;
            r = result;
        });

    for(auto& t : producers)
        t.join();
    for(int i = CONSUMERS; i--;)
        q.push(STOP_MSG);
    for(auto& t : consumers)
        t.join();

    constexpr uint64_t expected_result = (N_STRESS_MSG + 1) * .5 * (+N_STRESS_MSG * +PRODUCERS);
    constexpr uint64_t consumer_result_min = expected_result / CONSUMERS / 10;
    uint64_t result = 0;
    for(auto& r : results) {
        BOOST_WARN_GT(r, consumer_result_min); // Make sure a consumer didn't starve. False positives are possible here.
        result += r;
    }
    int64_t result_diff = result - expected_result;
    BOOST_CHECK_EQUAL(result_diff, 0);
}

using stress_cached_queues = boost::mpl::list<
    RetryDecorator<AtomicQueue<unsigned, CAPACITY>>,
    RetryDecorator<AtomicQueue2<unsigned, CAPACITY>>,
    RetryDecorator<AtomicQueue<unsigned, CAPACITY, 0u, true, true, false, true>>,
    RetryDecorator<AtomicQueue2<unsigned, CAPACITY, true, true, false, true>>,

    RetryDecorator<CapacityArgAdaptor<AtomicQueueB<unsigned>, CAPACITY>>,
    RetryDecorator<CapacityArgAdaptor<AtomicQueueB2<unsigned>, CAPACITY>>,
    RetryDecorator<CapacityArgAdaptor<AtomicQueueB<unsigned, std::allocator<unsigned>, 0u, true, false, true>, CAPACITY>>,
    RetryDecorator<CapacityArgAdaptor<AtomicQueueB2<unsigned, std::allocator<unsigned>, true, false, true>, CAPACITY>>
>;

// Check thread-owned ProducerCache/ConsumerCache in both SPSC and 3P/3C MPMC stress workloads.
BOOST_AUTO_TEST_CASE_TEMPLATE(stress_cached, Queue, stress_cached_queues) {
    enum {
        PRODUCERS = Queue::is_spsc() ? 1 : 3,
        CONSUMERS = Queue::is_spsc() ? 1 : 3
    };
    using T = typename Queue::value_type;

    Queue q;
    Barrier2 barrier = {{PRODUCERS + CONSUMERS}};

    std::thread producers[PRODUCERS];
    for(auto& producer : producers)
        producer = std::thread([&q, &barrier]() {
            ProducerOf<Queue> p{q};
            barrier.countdown();
            for(T n = N_STRESS_MSG; n; --n)
                p.push(q, n);
        });

    uint64_t results[CONSUMERS];
    std::thread consumers[CONSUMERS];
    for(auto& consumer : consumers)
        consumer = std::thread([&q, &barrier, &r = results[&consumer - consumers]]() {
            ConsumerOf<Queue> c{q};
            barrier.countdown();
            uint64_t result = 0;
            for(T n; (n = c.pop(q)) != static_cast<T>(STOP_MSG);)
                result += n;
            r = result;
        });

    for(auto& t : producers)
        t.join();
    {
        ProducerOf<Queue> p{q};
        for(int i = CONSUMERS; i--;)
            p.push(q, STOP_MSG);
    }
    for(auto& t : consumers)
        t.join();

    constexpr uint64_t expected_result = (N_STRESS_MSG + 1) * .5 * (+N_STRESS_MSG * +PRODUCERS);
    constexpr uint64_t consumer_result_min = expected_result / CONSUMERS / 10;
    uint64_t result = 0;
    for(auto& r : results) {
        BOOST_WARN_GT(r, consumer_result_min);
        result += r;
    }
    int64_t result_diff = result - expected_result;
    BOOST_CHECK_EQUAL(result_diff, 0);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

namespace {

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class T, class State>
struct test_stateful_allocator : std::allocator<T> {
    State state;
    test_stateful_allocator() = delete;

    // disambiguate constructor with std::nullptr_t
    // std::in_place available since C++17
    test_stateful_allocator(std::nullptr_t, const State& s) noexcept
        : state(s) {}

    test_stateful_allocator(const test_stateful_allocator& other) noexcept
        : std::allocator<T>(other), state(other.state) {}

    template<class U>
    test_stateful_allocator(const test_stateful_allocator<U, State>& other) noexcept
        : state(other.state) {}

    test_stateful_allocator& operator=(const test_stateful_allocator& other) noexcept {
        state = other.state;
        return *this;
    }

    ~test_stateful_allocator() noexcept = default;

    template<class U>
    struct rebind {
        using other = test_stateful_allocator<U, State>;
    };
};

// Required by boost-test
template<class T, class State>
std::ostream& operator<<(std::ostream& os, const test_stateful_allocator<T, State>& allocator) {
    return os << allocator.state;
}

template<class T1, class T2, class State>
bool operator==(const test_stateful_allocator<T1, State>& lhs, const test_stateful_allocator<T2, State>& rhs) {
    return lhs.state == rhs.state;
}

template<class T1, class T2, class State>
bool operator!=(const test_stateful_allocator<T1, State>& lhs, const test_stateful_allocator<T2, State>& rhs) {
    return !(lhs.state == rhs.state);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

} // namespace

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

using move_only_element_queues = boost::mpl::list<
    AtomicQueue2<std::unique_ptr<int>, CAPACITY>,
    CapacityArgAdaptor<AtomicQueueB2<std::unique_ptr<int>>, CAPACITY>
>;

BOOST_AUTO_TEST_CASE_TEMPLATE(move_only_element, Queue, move_only_element_queues) {
    Queue q;

    BOOST_CHECK(q.was_empty());
    BOOST_CHECK_EQUAL(q.was_size(), 0u);
    std::unique_ptr<int> p{new int{1}};
    BOOST_REQUIRE(q.try_push(std::move(p)));
    BOOST_CHECK(!p);
    BOOST_CHECK(!q.was_empty());
    BOOST_CHECK_EQUAL(q.was_size(), 1u);

    p.reset(new int{2});
    q.push(std::move(p));
    BOOST_REQUIRE(!p);
    BOOST_CHECK(!q.was_empty());
    BOOST_CHECK_EQUAL(q.was_size(), 2u);

    BOOST_REQUIRE(q.try_pop(p));
    BOOST_REQUIRE(p.get());
    BOOST_CHECK_EQUAL(*p, 1);
    BOOST_CHECK(!q.was_empty());
    BOOST_CHECK_EQUAL(q.was_size(), 1u);

    p = q.pop();
    BOOST_REQUIRE(p.get());
    BOOST_CHECK_EQUAL(*p, 2);
    BOOST_CHECK(q.was_empty());
    BOOST_CHECK_EQUAL(q.was_size(), 0u);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

BOOST_AUTO_TEST_CASE(allocator_constructor_only_b) {
    using allocator_type = test_stateful_allocator<int, std::string>;
    const auto allocator = allocator_type(nullptr, "Capybara");

    AtomicQueueB<int, allocator_type> q(2, allocator);

    BOOST_CHECK_EQUAL(q.get_allocator(), allocator);
    auto q2 = std::move(q);
    BOOST_CHECK_EQUAL(q2.get_allocator(), allocator);
}

BOOST_AUTO_TEST_CASE(allocator_constructor_only_b2) {
    using allocator_type = test_stateful_allocator<std::unique_ptr<int>, std::string>;
    const auto allocator = allocator_type(nullptr, "Fox");

    AtomicQueueB2<std::unique_ptr<int>, allocator_type> q(2, allocator);

    BOOST_CHECK_EQUAL(q.get_allocator(), allocator);
    auto q2 = std::move(q);
    BOOST_CHECK_EQUAL(q2.get_allocator(), allocator);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

namespace {

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

struct ConstructorError {};

struct ThrowingElement {
    static unsigned n_live; // Number of currently alive instances.
    static unsigned n_attempts; // Number of default-constructions attempted.
    static unsigned throw_at; // Throw on the throw_at'th attempt.

    ThrowingElement() {
        if(++n_attempts == throw_at)
            throw ConstructorError{};
        ++n_live;
    }

    ~ThrowingElement() noexcept {
        --n_live;
    }

    ThrowingElement(ThrowingElement const&) = delete;
    ThrowingElement& operator=(ThrowingElement const&) = delete;
};
unsigned ThrowingElement::n_live;
unsigned ThrowingElement::n_attempts;
unsigned ThrowingElement::throw_at;

template<class T>
struct CountingAllocator {
    using value_type = T;

    static size_t n_allocated_bytes, n_allocated_bytes_max;

    CountingAllocator() noexcept = default;

    template<class U>
    CountingAllocator(CountingAllocator<U> const&) noexcept {}

    T* allocate(size_t n) {
        auto p = static_cast<T*>(::operator new(n));
        n_allocated_bytes += n;
        n_allocated_bytes_max = max_value(n_allocated_bytes, n_allocated_bytes_max);
        return p;
    }

    void deallocate(T* p, size_t n) noexcept {
        ::operator delete(p);
        n_allocated_bytes -= n;
    }

    template<class U> friend bool operator==(CountingAllocator const&, CountingAllocator<U> const&) noexcept { return true; }
    template<class U> friend bool operator!=(CountingAllocator const&, CountingAllocator<U> const&) noexcept { return false; }
};
template<class T> size_t CountingAllocator<T>::n_allocated_bytes;
template<class T> size_t CountingAllocator<T>::n_allocated_bytes_max;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

} // namespace

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

BOOST_AUTO_TEST_CASE(constructor_strong_exception_safety) {
    using Queue = AtomicQueueB2<ThrowingElement, CountingAllocator<ThrowingElement>>;
    using StorageAllocator = std::allocator_traits<Queue::allocator_type>::rebind_alloc<unsigned char>;

    auto constexpr CAPACITY = Queue::round_up_capacity(8);
    static_assert(CAPACITY >= 8, "Invalid CAPACITY.");

    auto constexpr n_required_bytes = CAPACITY * (sizeof(Queue::value_type) + sizeof(AtomicState));
    static_assert(n_required_bytes >= CAPACITY * 2, "Invalid n_required_bytes.");

    // An exception thrown while constructing the elements must leave no constructed elements alive and leak no memory.
    for(auto throw_at : {1u, CAPACITY/2, CAPACITY}) {
        BOOST_CHECK_LE(throw_at, CAPACITY);
        ThrowingElement::throw_at = throw_at;
        ThrowingElement::n_live = 0;
        ThrowingElement::n_attempts = 0;
        StorageAllocator::n_allocated_bytes = 0;
        StorageAllocator::n_allocated_bytes_max = 0;

        BOOST_CHECK_THROW(Queue q{CAPACITY}, ConstructorError);

        BOOST_CHECK_EQUAL(ThrowingElement::n_attempts, throw_at); // Expected number of elements must have been constructed.
        BOOST_CHECK_EQUAL(ThrowingElement::n_live, 0); // Successfully constructed elements must have been destroyed.

        BOOST_CHECK_EQUAL(StorageAllocator::n_allocated_bytes_max, n_required_bytes); // States and elements arrays must have been allocated.
        BOOST_CHECK_EQUAL(StorageAllocator::n_allocated_bytes, 0); // States and elements arrays must have been deallocated.
    }
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

using move_constructor_assignment_queues = boost::mpl::list<
    CapacityArgAdaptor<AtomicQueueB<int>, 2>,
    CapacityArgAdaptor<AtomicQueueB2<std::unique_ptr<int>>, 2>
>;

BOOST_AUTO_TEST_CASE_TEMPLATE(move_constructor_assignment, Queue, move_constructor_assignment_queues) {
    Queue q;
    auto const capacity = q.capacity();
    BOOST_CHECK_GE(capacity, 2);

    Queue q2 = std::move(q);
    BOOST_CHECK(!q.capacity());
    BOOST_CHECK_EQUAL(q2.capacity(), capacity);

    q = std::move(q2);
    BOOST_CHECK_EQUAL(q.capacity(), capacity);
    BOOST_CHECK(!q2.capacity());
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Start the push/pop counters just below 2^32 to cross the 32-bit counter wraparound quickly.
template<class Queue>
struct CounterWraparound : Queue {
    CounterWraparound() noexcept {
        this->end_.store(-1u - this->capacity(), X);
        this->beg_.store(-1u - this->capacity(), X);
    }
};

// Keep the queue full while the counters cross 2^32, so that every ring-buffer slot is occupied across the wraparound.
template<class Queue>
void check_counter_wraparound() {
    {
        CounterWraparound<Queue> q;
        auto const capacity = q.capacity();
        unsigned pushed = 0, popped = 0;
        for(unsigned i = 0; i < 3 * capacity; ++i) {
            while(q.try_push(++pushed)) // Must not block, even in a slot used both before and after the wraparound.
                ;
            --pushed;
            BOOST_CHECK_EQUAL(q.was_size(), capacity);
            unsigned element = 0;
            BOOST_CHECK(q.try_pop(element));
            BOOST_CHECK_EQUAL(element, ++popped); // FIFO order across the wraparound.
        }
    }
    {
        CounterWraparound<Queue> q;
        auto pcache = q.producer_cache();
        auto ccache = q.consumer_cache();
        auto const capacity = q.capacity();
        unsigned pushed = 0, popped = 0;
        for(unsigned i = 0; i < 3 * capacity; ++i) {
            while(pcache.try_push(q, ++pushed)) // Must not block across wraparound with cached peer indices.
                ;
            --pushed;
            BOOST_CHECK_EQUAL(q.was_size(), capacity);
            unsigned element = 0;
            BOOST_CHECK(ccache.try_pop(q, element));
            BOOST_CHECK_EQUAL(element, ++popped);
        }
    }
}

// The timeout turns a try_push spinning on an occupied slot into a test failure, rather than a hang.
BOOST_AUTO_TEST_CASE(counter_wraparound, *boost::unit_test::timeout(10)) {
    // Non-power-of-2 capacities, with no rounding up because MINIMIZE_CONTENTION is false.
    check_counter_wraparound<AtomicQueue<unsigned, 3, 0u, false>>();
    check_counter_wraparound<AtomicQueue<unsigned, 5, 0u, false, false, false, true>>();
    check_counter_wraparound<AtomicQueue2<unsigned, 3, false>>();
    check_counter_wraparound<AtomicQueue2<unsigned, 7, false, false, false, true>>();
    // Power-of-2 capacities (MPMC and SPSC, including capacity == 1).
    check_counter_wraparound<AtomicQueue<unsigned, 1, 0u, false>>();
    check_counter_wraparound<AtomicQueue<unsigned, 1, 0u, false, false, false, true>>();
    check_counter_wraparound<AtomicQueue<unsigned, 4, 0u, false>>();
    check_counter_wraparound<AtomicQueue<unsigned, 4, 0u, false, false, false, true>>();
    check_counter_wraparound<AtomicQueue2<unsigned, 3>>();
    check_counter_wraparound<AtomicQueue2<unsigned, 3, true, true, false, true>>();
    check_counter_wraparound<CapacityArgAdaptor<AtomicQueueB<unsigned>, 3>>();
    check_counter_wraparound<CapacityArgAdaptor<AtomicQueueB<unsigned, std::allocator<unsigned>, 0u, true, false, true>, 3>>();
    check_counter_wraparound<CapacityArgAdaptor<AtomicQueueB2<unsigned>, 3>>();
    check_counter_wraparound<CapacityArgAdaptor<AtomicQueueB2<unsigned, std::allocator<unsigned>, true, false, true>, 3>>();
}

template<class Queue>
struct CounterAccess : Queue {
    void set_counters(uint64_t end, uint64_t beg) noexcept {
        using Counter = decltype(this->end_.load(X));
        this->end_.store(static_cast<Counter>(end), X);
        this->beg_.store(static_cast<Counter>(beg), X);
    }
};

template<class Cache, class Queue, class T>
auto can_cache_try_push_(int) -> decltype(void(std::declval<Cache&>().try_push(std::declval<Queue&>(), std::declval<T>())), std::true_type{});
template<class, class, class>
std::false_type can_cache_try_push_(long);

template<class Cache, class Queue, class T>
auto can_cache_try_pop_(int) -> decltype(void(std::declval<Cache&>().try_pop(std::declval<Queue&>(), std::declval<T&>())), std::true_type{});
template<class, class, class>
std::false_type can_cache_try_pop_(long);

template<class Queue>
void check_index_cache_mixed_and_edges(uint64_t const* offsets, size_t n_offsets) {
    // 1. Fresh caches created at every boundary offset must miss on empty queue and work across fill/drain.
    for(size_t oi = 0; oi < n_offsets; ++oi) {
        CounterAccess<Queue> q;
        auto const capacity = q.capacity();
        q.set_counters(offsets[oi], offsets[oi]);
        auto fresh_p = q.producer_cache();
        auto fresh_c = q.consumer_cache();
        unsigned element = 0;
        BOOST_CHECK(!fresh_c.try_pop(q, element));
        for(unsigned i = 1; i <= capacity; ++i)
            BOOST_CHECK(fresh_p.try_push(q, i));
        BOOST_CHECK(!fresh_p.try_push(q, capacity + 1u));
        for(unsigned i = 1; i <= capacity; ++i) {
            BOOST_CHECK(fresh_c.try_pop(q, element));
            BOOST_CHECK_EQUAL(element, i);
        }
        BOOST_CHECK(!fresh_c.try_pop(q, element));

        // Caches created on a pre-populated (partial and full) queue must observe existing elements/space.
        for(unsigned i = 1; i <= capacity; ++i)
            BOOST_CHECK(q.try_push(i));
        auto full_p = q.producer_cache();
        auto full_c = q.consumer_cache();
        BOOST_CHECK(!q.try_push(capacity + 1u, full_p));
        for(unsigned i = 1; i <= capacity; ++i) {
            BOOST_CHECK(q.try_pop(element, full_c));
            BOOST_CHECK_EQUAL(element, i);
        }
        BOOST_CHECK(!q.try_pop(element, full_c));
    }

    // 2. Populated caches remain safe across strictly forward blocking jumps (2^31+1 and 2^32 wraparound).
    {
        CounterAccess<Queue> q;
        auto const capacity = q.capacity();
        auto pcache = q.producer_cache();
        auto ccache = q.consumer_cache();
        unsigned element = 0;

        BOOST_CHECK(!ccache.try_pop(q, element));
        BOOST_CHECK(pcache.try_push(q, 1u));
        BOOST_CHECK(ccache.try_pop(q, element));
        BOOST_CHECK_EQUAL(element, 1u);
        BOOST_CHECK(!ccache.try_pop(q, element));

        uint64_t const jumps[] = {0x80000001u, uint64_t{~0u} - capacity - 1u};
        for(uint64_t offset : jumps) {
            q.set_counters(offset, offset);
            BOOST_CHECK(!ccache.try_pop(q, element));

            // Blocking push/pop followed by cached try_pop on empty must fail (never spin).
            q.push(2u);
            BOOST_CHECK_EQUAL(q.pop(), 2u);
            BOOST_CHECK(!ccache.try_pop(q, element));

            // Fill via blocking push, then cached try_push must fail (never spin).
            for(unsigned i = 1; i <= capacity; ++i)
                q.push(i);
            BOOST_CHECK(!pcache.try_push(q, capacity + 1u));

            // Drain via cached try_pop and verify FIFO order.
            for(unsigned i = 1; i <= capacity; ++i) {
                BOOST_CHECK(ccache.try_pop(q, element));
                BOOST_CHECK_EQUAL(element, i);
            }
            BOOST_CHECK(!ccache.try_pop(q, element));
        }
    }

    // 3. Verify optimist peer advancing ahead (beg > end for waiting pop(), end - beg > cap for waiting push()).
    {
        CounterAccess<Queue> q2;
        auto const capacity = q2.capacity();
        auto p2 = q2.producer_cache();
        auto c2 = q2.consumer_cache();
        unsigned element = 0;
        q2.set_counters(100u, 102u); // 2 waiting optimist consumers (beg > end).
        BOOST_CHECK(!c2.try_pop(q2, element));
        BOOST_CHECK(p2.try_push(q2, 77u)); // Must succeed (not full), writes slot 100.
        q2.set_counters(101u, 100u); // Reclaim slot 100 cleanly.
        c2 = q2.consumer_cache();
        BOOST_CHECK(c2.try_pop(q2, element));
        BOOST_CHECK_EQUAL(element, 77u);
        BOOST_CHECK(!c2.try_pop(q2, element));

        q2.set_counters(101u + capacity + 2u, 101u); // 2 waiting optimist producers (end - beg > cap).
        BOOST_CHECK(!p2.try_push(q2, 99u));
        q2.set_counters(101u, 101u);
        p2 = q2.producer_cache();
        c2 = q2.consumer_cache();
        BOOST_CHECK(p2.try_push(q2, 55u));
        BOOST_CHECK(c2.try_pop(q2, element));
        BOOST_CHECK_EQUAL(element, 55u);
    }
}

BOOST_AUTO_TEST_CASE(index_cache_edge_cases, *boost::unit_test::timeout(10)) {
    using Q32 = AtomicQueue<unsigned, 4, 0u, false, false, false, true>;
    using Q64 = AtomicQueue<unsigned, 5, 0u, false, false, false, true>;

    static_assert(sizeof(Q32::ProducerCache) == sizeof(unsigned), "32-bit ProducerCache must be 4 bytes.");
    static_assert(sizeof(Q32::ConsumerCache) == sizeof(unsigned), "32-bit ConsumerCache must be 4 bytes.");
    static_assert(sizeof(Q64::ProducerCache) == sizeof(uint64_t), "64-bit ProducerCache must be 8 bytes.");
    static_assert(sizeof(Q64::ConsumerCache) == sizeof(uint64_t), "64-bit ConsumerCache must be 8 bytes.");

    static_assert(!std::is_default_constructible<Q32::ProducerCache>::value, "ProducerCache must not be default constructible.");
    static_assert(!std::is_default_constructible<Q32::ConsumerCache>::value, "ConsumerCache must not be default constructible.");
    static_assert(!std::is_default_constructible<Q64::ProducerCache>::value, "ProducerCache must not be default constructible.");
    static_assert(!std::is_default_constructible<Q64::ConsumerCache>::value, "ConsumerCache must not be default constructible.");

    static_assert(std::is_trivially_copyable<Q32::ProducerCache>::value, "ProducerCache must be trivially copyable.");
    static_assert(std::is_trivially_copyable<Q32::ConsumerCache>::value, "ConsumerCache must be trivially copyable.");
    static_assert(std::is_trivially_copyable<Q64::ProducerCache>::value, "ProducerCache must be trivially copyable.");
    static_assert(std::is_trivially_copyable<Q64::ConsumerCache>::value, "ConsumerCache must be trivially copyable.");

    static_assert(!std::is_same<Q32::ProducerCache, Q32::ConsumerCache>::value, "ProducerCache and ConsumerCache must be distinct.");
    static_assert(!std::is_same<Q32::ProducerCache, Q64::ProducerCache>::value, "32-bit and 64-bit caches must be distinct.");

    static_assert(decltype(can_cache_try_push_<Q32::ProducerCache, Q32, unsigned>(0))::value, "");
    static_assert(!decltype(can_cache_try_pop_<Q32::ProducerCache, Q32, unsigned>(0))::value, "");
    static_assert(decltype(can_cache_try_pop_<Q32::ConsumerCache, Q32, unsigned>(0))::value, "");
    static_assert(!decltype(can_cache_try_push_<Q32::ConsumerCache, Q32, unsigned>(0))::value, "");
    static_assert(!decltype(can_cache_try_push_<Q32::ProducerCache, Q64, unsigned>(0))::value, "");
    static_assert(!decltype(can_cache_try_pop_<Q64::ConsumerCache, Q32, unsigned>(0))::value, "");

    static_assert(std::is_base_of<NoToken, ProducerOf<Q32>>::value, "Optimist queue must not use cached try_push.");
    static_assert(!std::is_base_of<NoToken, ProducerOf<RetryDecorator<Q32>>>::value, "RetryDecorator<AtomicQueue> must use IndexCache.");
    static_assert(!std::is_base_of<NoToken, ConsumerOf<RetryDecorator<Q32>>>::value, "RetryDecorator<AtomicQueue> must use IndexCache.");
#ifdef ATOMIC_QUEUE_TEST_MUTEX
    static_assert(std::is_base_of<NoToken, ProducerOf<RetryDecorator<AtomicQueueMutex<unsigned, 4, std::mutex>>>>::value, "");
    static_assert(std::is_base_of<NoToken, ConsumerOf<RetryDecorator<AtomicQueueMutex<unsigned, 4, std::mutex>>>>::value, "");
#endif

    uint64_t const offsets32[] = {0u, 0x7FFFFFFCu, 0x80000001u, 0xFFFFFFFCu, 0xFFFFFFFFu};
    check_index_cache_mixed_and_edges<AtomicQueue<unsigned, 1, 0u, false, false, false, true>>(offsets32, 5);
    check_index_cache_mixed_and_edges<AtomicQueue<unsigned, 4, 0u, false, false, false, true>>(offsets32, 5);
    check_index_cache_mixed_and_edges<AtomicQueue<unsigned, 4, 0u, true, true, false, false>>(offsets32, 5);
    check_index_cache_mixed_and_edges<AtomicQueue2<unsigned, 4, true, true, false, true>>(offsets32, 5);
    check_index_cache_mixed_and_edges<AtomicQueue2<unsigned, 4, true, true, false, false>>(offsets32, 5);
    check_index_cache_mixed_and_edges<CapacityArgAdaptor<AtomicQueueB<unsigned, std::allocator<unsigned>, 0u, true, false, true>, 4>>(offsets32, 5);
    check_index_cache_mixed_and_edges<CapacityArgAdaptor<AtomicQueueB<unsigned>, 4>>(offsets32, 5);
    check_index_cache_mixed_and_edges<CapacityArgAdaptor<AtomicQueueB2<unsigned, std::allocator<unsigned>, true, false, true>, 4>>(offsets32, 5);
    check_index_cache_mixed_and_edges<CapacityArgAdaptor<AtomicQueueB2<unsigned>, 4>>(offsets32, 5);

    uint64_t const offsets64[] = {0u, 0x80000001u, 0xFFFFFFFCu, ~uint64_t{0} - 15u};
    check_index_cache_mixed_and_edges<AtomicQueue<unsigned, 5, 0u, false, false, false, true>>(offsets64, 4);
    check_index_cache_mixed_and_edges<AtomicQueue<unsigned, 5, 0u, false, false, false, false>>(offsets64, 4);
    check_index_cache_mixed_and_edges<AtomicQueue2<unsigned, 7, false, false, false, true>>(offsets64, 4);
    check_index_cache_mixed_and_edges<AtomicQueue2<unsigned, 7, false, false, false, false>>(offsets64, 4);

    // Fresh cache at UINT64_MAX - capacity must miss on empty 64-bit queue.
    {
        CounterAccess<AtomicQueue<unsigned, 5, 0u, false, false, false, true>> q;
        q.set_counters(~uint64_t{0} - q.capacity(), ~uint64_t{0} - q.capacity());
        auto fresh_c = q.consumer_cache();
        unsigned element = 0;
        BOOST_CHECK(!fresh_c.try_pop(q, element));
    }

    // Move-only elements with both cache.try_push/try_pop and queue.try_push/try_pop overloads.
    AtomicQueue2<std::unique_ptr<int>, 4> mq;
    auto pcache = mq.producer_cache();
    auto ccache = mq.consumer_cache();
    std::unique_ptr<int> p{new int{42}};
    BOOST_REQUIRE(pcache.try_push(mq, std::move(p)));
    BOOST_CHECK(!p);
    BOOST_REQUIRE(ccache.try_pop(mq, p));
    BOOST_REQUIRE(p.get());
    BOOST_CHECK_EQUAL(*p, 42);
    BOOST_CHECK(!ccache.try_pop(mq, p));

    p.reset(new int{99});
    BOOST_REQUIRE(mq.try_push(std::move(p), pcache));
    BOOST_CHECK(!p);
    BOOST_REQUIRE(mq.try_pop(p, ccache));
    BOOST_REQUIRE(p.get());
    BOOST_CHECK_EQUAL(*p, 99);
    BOOST_CHECK(!mq.try_pop(p, ccache));
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

BOOST_AUTO_TEST_CASE(try_push_pop) {
    using Queue = atomic_queue::AtomicQueueB2<
      /* T = */ float,
      /* A = */ std::allocator<float>,
      /* MAXIMIZE_THROUGHPUT */ true,
      /* TOTAL_ORDER = */ true,
      /* SPSC = */ true
      >;

    constexpr unsigned CAPACITY = CACHE_LINE_SIZE * CACHE_LINE_SIZE;
    Queue q(CAPACITY);
    BOOST_CHECK_EQUAL(q.capacity(), CAPACITY);
    BOOST_CHECK(q.was_empty());
    BOOST_CHECK(!q.was_full());
    BOOST_CHECK_EQUAL(q.was_size(), 0u);

    // try_pop on empty queue must fail.
    float v = -1;
    BOOST_CHECK(!q.try_pop(v));
    BOOST_CHECK_EQUAL(v, -1);

    for(unsigned i = 1; i <= CAPACITY; ++i)
        BOOST_CHECK(q.try_push(i));

    BOOST_CHECK(!q.was_empty());
    BOOST_CHECK(q.was_full());
    BOOST_CHECK_EQUAL(q.was_size(), CAPACITY);

    for(unsigned i = 1; i <= CAPACITY; ++i)
        BOOST_CHECK(!q.try_push(i));

    BOOST_CHECK(!q.was_empty());
    BOOST_CHECK(q.was_full());
    BOOST_CHECK_EQUAL(q.was_size(), CAPACITY);

    for(unsigned i = 1; i <= CAPACITY; ++i) {
        BOOST_CHECK(q.try_pop(v));
        BOOST_CHECK_EQUAL(v, static_cast<float>(i));
    }

    BOOST_CHECK(q.was_empty());
    BOOST_CHECK(!q.was_full());
    BOOST_CHECK_EQUAL(q.was_size(), 0u);

    // try_pop on empty queue must fail again.
    v = -1;
    BOOST_CHECK(!q.try_pop(v));
    BOOST_CHECK_EQUAL(v, -1);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class Queue>
ATOMIC_QUEUE_NOINLINE auto q_was_size(Queue const& q) noexcept { return q.was_size(); }

BOOST_AUTO_TEST_CASE(size) {
    atomic_queue::RetryDecorator<atomic_queue::AtomicQueueB2<float>> q(10);
    BOOST_CHECK_EQUAL(q.capacity(), CACHE_LINE_SIZE * CACHE_LINE_SIZE);
    BOOST_CHECK(q.was_empty());
    BOOST_CHECK(!q.was_full());
    BOOST_CHECK_EQUAL(q_was_size(q), 0u);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////


#ifdef ATOMIC_QUEUE_TEST_SPINLOCK
BOOST_AUTO_TEST_CASE(unfair_spinlock) {
    UnfairSpinlock m;
    unsigned counter = 0;
    auto work = [&] {
        for(int i = 0; i < 100000; ++i) {
            UnfairSpinlock::scoped_lock lock(m);
            ++counter;
        }
    };
    std::thread a(work), b(work);
    a.join();
    b.join();
    BOOST_CHECK_EQUAL(counter, 200000u);

    AtomicQueueMutex<unsigned, 2, UnfairSpinlock> q;
    unsigned v = 0;
    BOOST_CHECK(q.try_push(7u));
    BOOST_CHECK(q.try_pop(v));
    BOOST_CHECK_EQUAL(v, 7u);
}

// The timeout turns a lock that never succeeds into a test failure, rather than a hang.
BOOST_AUTO_TEST_CASE(ticket_spinlock, *boost::unit_test::timeout(10)) {
    TicketSpinlock m;
    unsigned ticket = 0;

    // BasicLockable interface: unlock() without the ticket.
    for(; ticket < 4; ++ticket) {
        BOOST_CHECK_EQUAL(m.lock(), ticket);
        m.unlock();
    }

    { TicketSpinlock::scoped_lock g(m); }
    { std::lock_guard<TicketSpinlock> g(m); }
    { std::unique_lock<TicketSpinlock> g(m); }
    ticket += 3;

    BOOST_CHECK_EQUAL(m.lock(), ticket);
    m.unlock(ticket);
}
#endif // ATOMIC_QUEUE_TEST_SPINLOCK

#ifdef ATOMIC_QUEUE_TEST_MUTEX
template<class Queue>
void check_was_empty_was_full() {
    Queue q;
    Queue const& c = q; // was_empty and was_full are const member functions.
    BOOST_CHECK(c.was_empty());
    BOOST_CHECK(!c.was_full());
    BOOST_CHECK(q.try_push(1u));
    BOOST_CHECK(!c.was_empty());
    BOOST_CHECK(!c.was_full());
    BOOST_CHECK(q.try_push(2u));
    BOOST_CHECK(!c.was_empty());
    BOOST_CHECK(c.was_full());
}

BOOST_AUTO_TEST_CASE(mutex_queue_was_empty_was_full) {
    check_was_empty_was_full<AtomicQueueSpinlock<unsigned, 2>>();
    check_was_empty_was_full<AtomicQueueMutex<unsigned, 2, std::mutex>>();
}
#endif // ATOMIC_QUEUE_TEST_MUTEX

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

BOOST_AUTO_TEST_CASE(power_of_2) {
    using atomic_queue::details::round_up_to_power_of_2;

    // These are compile-time only tests.
    static_assert(round_up_to_power_of_2(0u) == 0u, "");
    static_assert(round_up_to_power_of_2(1u) == 1u, "");
    static_assert(round_up_to_power_of_2(2u) == 2u, "");
    static_assert(round_up_to_power_of_2(3u) == 4u, "");
    static_assert(round_up_to_power_of_2(127u) == 128u, "");
    static_assert(round_up_to_power_of_2(128u) == 128u, "");
    static_assert(round_up_to_power_of_2(129u) == 256u, "");
    static_assert(round_up_to_power_of_2(0x40000000u - 1) == 0x40000000u, "");
    static_assert(round_up_to_power_of_2(0x40000000u    ) == 0x40000000u, "");
    static_assert(round_up_to_power_of_2(0x40000000u + 1) == 0x80000000u, "");

    // Silence "Test case power_of_2 did not check any assertions" Boost.Test warning.
    BOOST_CHECK(1);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

auto const bits0 = details::IndexBits<0>{};
auto const bits1 = details::IndexBits<1>{};
auto const bits2 = details::IndexBits<2>{};
auto const bits3 = details::IndexBits<3>{};
auto const bits4 = details::IndexBits<4>{};

using remap_index_fns = boost::mpl::list<
    details::RemapXor,
#ifdef __BMI__
    details::RemapBmi,
#endif
    details::RemapAnd
>;

BOOST_AUTO_TEST_CASE_TEMPLATE(remap_index, Remap, remap_index_fns) {
    details::Remap0<Remap> remap;

    // BITS=0 does no remapping.
    for(unsigned i = 256; i--;)
        BOOST_CHECK_EQUAL(remap(bits0, i), i);

    // Swap bit 0 with bit 1.
    BOOST_CHECK_EQUAL(remap(bits1, 0b00u), 0b00u);
    BOOST_CHECK_EQUAL(remap(bits1, 0b01u), 0b10u);
    BOOST_CHECK_EQUAL(remap(bits1, 0b10u), 0b01u);
    BOOST_CHECK_EQUAL(remap(bits1, 0b11u), 0b11u);
    // High bits are preserved.
    BOOST_CHECK_EQUAL(remap(bits1, 0b100u), 0b100u);
    BOOST_CHECK_EQUAL(remap(bits1, 0b101u), 0b110u);

    // Swap bits [0:1] with bits [2:3].
    BOOST_CHECK_EQUAL(remap(bits2, 0b0001u), 0b0100u);
    BOOST_CHECK_EQUAL(remap(bits2, 0b0100u), 0b0001u);
    BOOST_CHECK_EQUAL(remap(bits2, 0b0110u), 0b1001u);
    BOOST_CHECK_EQUAL(remap(bits2, 0b1111u), 0b1111u);

    // Swap bits [0:2] with bits [3:5].
    BOOST_CHECK_EQUAL(remap(bits3, 0b000'001u), 0b001'000u);
    BOOST_CHECK_EQUAL(remap(bits3, 0b001'000u), 0b000'001u);

    // remap_index is its own inverse: applying it twice yields the original index.
    unsigned constexpr size = 1024;
    unsigned constexpr poison_unused_msb = -size;
    for(unsigned i = size; i--;) {
        BOOST_CHECK_EQUAL(remap(bits1, remap(bits1, i, size)), i);
        BOOST_CHECK_EQUAL(remap(bits2, remap(bits2, i, size)), i);
        BOOST_CHECK_EQUAL(remap(bits3, remap(bits3, i, size)), i);
        BOOST_CHECK_EQUAL(remap(bits4, remap(bits4, i, size)), i);
        BOOST_CHECK_EQUAL(remap(bits1, remap(bits1, i | poison_unused_msb, size)), i);
        BOOST_CHECK_EQUAL(remap(bits2, remap(bits2, i | poison_unused_msb, size)), i);
        BOOST_CHECK_EQUAL(remap(bits3, remap(bits3, i | poison_unused_msb, size)), i);
        BOOST_CHECK_EQUAL(remap(bits4, remap(bits4, i | poison_unused_msb, size)), i);
    }

    // remap_index is a bijection over any power-of-2 range that covers the swapped bits.
    constexpr unsigned N = 256; // 8-bit index.
    std::bitset<N> seen;
    BOOST_REQUIRE(seen.none());
    for(unsigned i = N; i--;) {
        auto j = remap(bits3, i); // Swap bits [0:2] with bits [3:5] in the 8-bit index.
        BOOST_CHECK_LT(j, N);
        seen.set(j);
    }
    BOOST_CHECK_EQUAL(seen.count(), N);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Local Variables:
// compile-command: "/bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 run_tests"
// End:
