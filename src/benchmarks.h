/* -*- mode: c++; c-basic-offset: 4; indent-tabs-mode: nil; tab-width: 4 -*- */
#ifndef ATOMIC_QUEUE_BENCHMARKS_H_INCLUDED
#define ATOMIC_QUEUE_BENCHMARKS_H_INCLUDED

#include "atomic_queue/defs.h"

#include <utility>
#include <type_traits>

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

namespace atomic_queue {

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

struct Context {
    int producers;
    int consumers;
};

template<class T> typename T::ContextType context_of_(int);
template<class T> NoContext context_of_(long);
template<class T> using ContextOf = decltype(context_of_<T>(0));

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

struct NoToken {
    template<class... Args>
    ATOMIC_QUEUE_INLINE constexpr NoToken(Args&&...) noexcept {}

    template<class Queue, class T>
    ATOMIC_QUEUE_INLINE static void push(Queue& q, T&& element) noexcept {
        q.push(std::forward<T>(element));
    }

    template<class Queue>
    ATOMIC_QUEUE_INLINE static auto pop(Queue& q) noexcept {
        return q.pop();
    }
};

template<class T> typename T::Producer producer_of_(int);
template<class T> NoToken producer_of_(long);

template<class T, class = void>
struct ProducerOf : decltype(producer_of_<T>(1)) {
    using Base = decltype(producer_of_<T>(1));
    using Base::Base;
};

template<class T> typename T::Consumer consumer_of_(int);
template<class T> NoToken consumer_of_(long);

template<class T, class = void>
struct ConsumerOf : decltype(consumer_of_<T>(1)) {
    using Base = decltype(consumer_of_<T>(1));
    using Base::Base;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class Queue, size_t Capacity>
struct CapacityArgAdaptor : Queue {
    ATOMIC_QUEUE_INLINE CapacityArgAdaptor()
        : Queue(Capacity)
    {}
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class Queue>
struct RetryDecorator : Queue {
    using T = typename Queue::value_type;

    using Queue::Queue;

    ATOMIC_QUEUE_INLINE void push(T element) noexcept {
        while(ATOMIC_QUEUE_UNLIKELY(!this->try_push(element)))
            spin_loop_pause();
    }

    ATOMIC_QUEUE_INLINE T pop() noexcept {
        T element;
        while(ATOMIC_QUEUE_UNLIKELY(!this->try_pop(element)))
            spin_loop_pause();
        return element;
    }
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Use the index cache in MPMC benchmarks only.

template<class Queue>
struct ProducerOf<RetryDecorator<Queue>, std::enable_if_t<!Type<Queue>::type::is_spsc()>> : Queue::ProducerCache {
    using Queue::ProducerCache::ProducerCache;

    template<class T>
    ATOMIC_QUEUE_INLINE void push(Queue& q, T&& element) noexcept {
        while(ATOMIC_QUEUE_UNLIKELY(!this->try_push(q, std::forward<T>(element))))
            spin_loop_pause();
    }
};

template<class Queue>
struct ConsumerOf<RetryDecorator<Queue>, std::enable_if_t<!Type<Queue>::type::is_spsc()>> : Queue::ConsumerCache {
    using Queue::ConsumerCache::ConsumerCache;

    using T = typename Queue::value_type;

    ATOMIC_QUEUE_INLINE T pop(Queue& q) noexcept {
        T element;
        while(ATOMIC_QUEUE_UNLIKELY(!this->try_pop(q, element)))
            spin_loop_pause();
        return element;
    }
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

} // atomic_queue

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#endif // ATOMIC_QUEUE_BENCHMARKS_H_INCLUDED
