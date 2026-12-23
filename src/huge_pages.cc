/* -*- mode: c++; c-basic-offset: 4; indent-tabs-mode: nil; tab-width: 4 -*- */
#include "huge_pages.h"

#include <system_error>
#include <cstdio>

#include <string.h>
#include <unistd.h>
#include <sys/mman.h>

#ifndef MAP_HUGE_SHIFT
#define MAP_HUGE_SHIFT 26
#endif

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

using namespace atomic_queue;
using std::fprintf;
using std::fputs;

static void default_advise_hugeadm_1GB() noexcept {
    fputs("Warning: Failed to allocate 1GB huge pages. Run \"sudo hugeadm --pool-pages-min 1GB:1 --pool-pages-max 1GB:1\".\n", stderr);
}

static void default_advise_hugeadm_2MB() noexcept {
    fputs("Warning: Failed to allocate 2MB huge pages. Run \"sudo hugeadm --pool-pages-min 2MB:16 --pool-pages-max 2MB:16\".\n", stderr);
}

atomic_queue::HugePages::WarnFn* atomic_queue::HugePages::warn_no_1GB_pages = default_advise_hugeadm_1GB;
atomic_queue::HugePages::WarnFn* atomic_queue::HugePages::warn_no_2MB_pages = default_advise_hugeadm_2MB;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

size_t const default_page_size = ::sysconf(_SC_PAGESIZE);

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

atomic_queue::HugePages::HugePages(Type t, size_t size) {
    void* p;
    size_t total_size;

#if ! MAP_HUGETLB
    t = PAGE_DEFAULT;
#endif

    for(;;) {
        unsigned flags = 0;
        size_t page_size = default_page_size;
#if MAP_HUGETLB
        if(t != PAGE_DEFAULT) {
            page_size = 1u << t;
            flags = (t << MAP_HUGE_SHIFT) | MAP_HUGETLB;
        }
#endif
        total_size = (size + (page_size - 1)) & ~(page_size - 1); // Round up to the page size.

        p = ::mmap(nullptr, total_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | flags, -1, 0);
        if(p != MAP_FAILED)
            break;

        // Try using smaller page sizes.
        if(t == PAGE_1GB) {
            t = PAGE_2MB;
            if(warn_no_1GB_pages) {
                warn_no_1GB_pages();
                warn_no_1GB_pages = 0; // Warn once.
            }
        }
        else if(t == PAGE_2MB) {
            t = PAGE_DEFAULT;
            if(warn_no_2MB_pages) {
                warn_no_2MB_pages();
                warn_no_2MB_pages = 0; // Warn once.
            }
        }
        else
            throw std::system_error(errno, std::system_category(), "mmap");
    }

    if(::mlock(p, total_size))
        fprintf(stderr, "Warning: mlock error: (%d)%s.\n", errno, strerror(errno));

    beg_ = static_cast<unsigned char*>(p);
    cur_ = beg_;
    end_ = beg_ + total_size;
}

atomic_queue::HugePages::~HugePages() noexcept {
    if(beg_)
        ::munmap(beg_, end_ - beg_);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

static ATOMIC_QUEUE_INLINE size_t round_up_to_l1d_prefetch_size(size_t size) noexcept {
    // rigtorp::SPSCQueue demands the double alignment.
    constexpr int N_CACHE_LINE_PREFETCH = 2;

    constexpr size_t CACHE_LINE_PREFETCH_MASK = N_CACHE_LINE_PREFETCH * CACHE_LINE_SIZE - 1;
    return (size + CACHE_LINE_PREFETCH_MASK) & ~CACHE_LINE_PREFETCH_MASK;
}

void* atomic_queue::HugePages::allocate(size_t size, std::nothrow_t) noexcept {
    size = round_up_to_l1d_prefetch_size(size);
    if(static_cast<size_t>(end_ - cur_) < size)
        return 0;
    void* p = cur_;
    cur_ += size;
    return p;
}

void* atomic_queue::HugePages::allocate(size_t size) {
    void* p = this->allocate(size, std::nothrow_t{});
    if(!p)
        throw std::bad_alloc();
    return p;
}

void atomic_queue::HugePages::deallocate(void* p, size_t size) noexcept {
    size = round_up_to_l1d_prefetch_size(size);
    auto q = cur_ - size;
    if(q == p) // Can only deallocate the last allocation at the end.
        cur_ = q;
    else
        std::abort();
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void atomic_queue::HugePages::check_huge_pages_leaks(char const* name) noexcept {
    if(!empty()) {
        fprintf(stderr, "%s: %zu bytes of HugePages memory leaked.\n", name, used());
        reset();
    }
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

atomic_queue::HugePages* atomic_queue::HugePages::instance = 0;

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
