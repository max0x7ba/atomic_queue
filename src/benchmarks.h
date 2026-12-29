/* -*- mode: c++; c-basic-offset: 4; indent-tabs-mode: nil; tab-width: 4 -*- */
#ifndef ATOMIC_QUEUE_BENCHMARKS_H_INCLUDED
#define ATOMIC_QUEUE_BENCHMARKS_H_INCLUDED

#include "atomic_queue/defs.h"

#include <utility>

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
template<class T> using ProducerOf = decltype(producer_of_<T>(1));

template<class T> typename T::Consumer consumer_of_(int);
template<class T> NoToken consumer_of_(long);
template<class T> using ConsumerOf = decltype(consumer_of_<T>(1));

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class Queue, size_t Capacity>
struct CapacityArgAdaptor : Queue {
    ATOMIC_QUEUE_INLINE CapacityArgAdaptor()
        : Queue(Capacity)
    {}
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

template<class T> typename T::ProducerCache producer_cache_of_(int);
template<class T> NoContext producer_cache_of_(long);
template<class T> using ProducerCacheOf = decltype(producer_cache_of_<T>(0));

template<class Queue>
struct RetryDecoratorBase : Queue {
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

template<class Queue, class = ProducerCacheOf<Queue>>
struct RetryDecorator : RetryDecoratorBase<Queue> {
    using T = typename Queue::value_type;

    using RetryDecoratorBase<Queue>::RetryDecoratorBase;

    struct Producer {
        typename Queue::ProducerCache cache_;

        ATOMIC_QUEUE_INLINE constexpr Producer(RetryDecorator const&) noexcept {}

        ATOMIC_QUEUE_INLINE void push(RetryDecorator& q, T element) noexcept {
            while(ATOMIC_QUEUE_UNLIKELY(!q.try_push(element, cache_)))
                spin_loop_pause();
        }
    };

    struct Consumer {
        typename Queue::ConsumerCache cache_;

        ATOMIC_QUEUE_INLINE constexpr Consumer(RetryDecorator const&) noexcept {}

        ATOMIC_QUEUE_INLINE T pop(RetryDecorator& q) noexcept {
            T element;
            while(ATOMIC_QUEUE_UNLIKELY(!q.try_pop(element, cache_)))
                spin_loop_pause();
            return element;
        }
    };
};

template<class Queue>
struct RetryDecorator<Queue, NoContext> : RetryDecoratorBase<Queue> {
    using RetryDecoratorBase<Queue>::RetryDecoratorBase;
};

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

} // atomic_queue

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#endif // ATOMIC_QUEUE_BENCHMARKS_H_INCLUDED
