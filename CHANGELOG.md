# Changelog

All notable changes to this project are documented in this file.

## [1.9.5] - 2026-12-25

### Fixed
- `AtomicQueue`, `AtomicQueue2` and `AtomicQueueMutex` index collisions after
  2^32 pushes, for non-power-of-2 sizes with `MINIMIZE_CONTENTION=false` (#113).
- `TicketSpinlock::unlock()` skipping a ticket, which hung the next `lock()` (#112).
- `AtomicQueueMutex` `was_empty()` and `was_full()` compilation errors (#114).
- `UnfairSpinlock` missing default constructor (#115).
- CMake build of the minimal benchmark with clang on Linux, which requires
  linking libatomic.
- Cross-architecture CI installing the target's native compiler (#116).

### Added
- `rigtorp::SPSCQueue` in the benchmarks.
- Unit tests for counter wraparound, spinlocks, and `AtomicQueueMutex`
  `was_empty()` and `was_full()`.
- "Common Use-Cases" section and queue types table in README.

### Changed
- Faster ring-buffer indexing in the `B` variants.
- Faster `was_size()` on x86_64.
- Refreshed Ryzen 5950X and 5825U benchmark results.

### Removed
- Outdated Intel i9-9900KS and Xeon Gold 6132 benchmark results.

## [1.9.4] - 2026-09-16

### Fixed
- Compilation errors with `-std=c++20` and `-std=c++23`.
- Meson build with Apple clang, which has no libatomic (#108).
- `AtomicQueueB2` rollback helper C++20 constructor error (#110).

### Changed
- Makefile CI now compiles with C++14, C++20 and C++23 standards.
- Makefile CI retired ubuntu-22.04 runners.

## [1.9.3] - 2026-09-15

### Fixed
- Cache line size on Apple Silicon (#106).
- `cpu_base_frequency` detection on AMD and ARM.
- Benchmark chart tooltips broken by a Highcharts update.
- `AtomicQueueB2` constructor is now strongly exception-safe (cleans up on
  allocation/construction failure).

### Added
- Capacity-limit assertions.
- `[[nodiscard]]` on `try_push` and `try_pop`.
- Better `is_always_lock_free` assertion under C++17.
- `constructor_strong_exception_safety` unit tests (including allocation-size checks).
- Cross-architecture CI under QEMU: ppc64, s390x, riscv, loongarch (#107).
- Minimal 4-CPU benchmark to Makefile, CMake, and Meson CI; `std::mutex`
  baseline in the minimal benchmark.
- Continuous Integrations status table and thread-cancellation notes in README.

### Changed
- Propagate `-latomic` dependency into Meson `pkg.generate`.
- Tighter GCC / GCC-ARM codegen flags; retired `-Wno-unused-variable` and
  `-Wpedantic` workarounds.
- Parse `/proc/cpuinfo` in a single pass.
- Refreshed Ryzen 5950X and 5825U benchmark results.

### Dependencies
- Bump `actions/checkout` from 6 to 7 (#105).

[1.9.5]: https://github.com/max0x7ba/atomic_queue/compare/v1.9.4...v1.9.5
[1.9.4]: https://github.com/max0x7ba/atomic_queue/compare/v1.9.3...v1.9.4
[1.9.3]: https://github.com/max0x7ba/atomic_queue/compare/v1.9.2...v1.9.3
