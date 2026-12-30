# Copyright (c) 2019 Maxim Egorushkin. MIT License. See the full licence in file LICENSE.

# Usage examples (assuming this directory is ~/src/atomic_queue):
#
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 all run_tests
#
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=ftlc all run_tests
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=ftlc run_benchmarks_ci
#
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=gcc-14 run_benchmarks_ci
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=gcc-14 run_benchmarks_quick
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=gcc-14 run_benchmarks_min_quick
#
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=gcc-14 run_benchmarks_n
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=gcc-14 run_benchmarks_min_n
#
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=clang-20 BUILD=debug TAGS run_tests
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=gcc-14 BUILD=debug run_tests
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=gcc-14 BUILD=sanitize run_tests
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=gcc-14 BUILD=sanitize2 run_tests
#
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=clang-20 run_tests run_benchmarks_min_quick
#
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=gcc-14 run_tests asm_throughput asm_latency
#
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=ftlc run_example
#
#   AQB=1 /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) T=1 TOOLSET=gcc-14 run_benchmarks_n
#
#   AQN=100000 AQB=131 taskset -c 8-15 time make -C ~/src/atomic_queue -Rj8 T=1 TOOLSET=gcc-14 CPPFLAGS="-DATOMIC_QUEUE_REMAP=RemapBmi" run_benchmarks_n TAG=5825u-RemapBmi
#   AQN=100000 AQB=131 taskset -c 8-15 time make -C ~/src/atomic_queue -Rj8 T=2 TOOLSET=gcc-14 CPPFLAGS="-DATOMIC_QUEUE_REMAP=RemapAnd" run_benchmarks_n TAG=5825u-RemapAnd
#   AQN=100000 AQB=131 taskset -c 8-15 time make -C ~/src/atomic_queue -Rj8 T=3 TOOLSET=gcc-14 CPPFLAGS="-DATOMIC_QUEUE_REMAP=RemapXor" run_benchmarks_n TAG=5825u-RemapXor
#
#   AQB=1 taskset -c 8-15:2 time make -C ~/src/atomic_queue -Rj4 T=1 TOOLSET=gcc-14 run_benchmarks_n N=2 TAG=5825u_4-smt0
#
# Build and run with multiple toolsets in parallel:
#
#   cd ~/src/atomic_queue && make T=3 distclean && /bin/time make -kRj$(nproc) T=3 CXXFLAGS=-std=c++23 TOOLSET=gcc-11,gcc-12,gcc-13,gcc-14,clang-18,clang-19,clang-20
#   /bin/time make -C ~/src/atomic_queue -Rj$(nproc) T=3 TOOLSET=gcc-11,gcc-12,gcc-13,gcc-14,clang-18,clang-19,clang-20 BUILD=debug all run_tests
#
# Additional CPPFLAGS, CXXFLAGS, LDLIBS, LDFLAGS can come from the command line, e.g. make CPPFLAGS='-I<my-include-dir>', or from environment variables.  For example, also produce assembly outputs:
#
#   /bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) CPPFLAGS="-DATOMIC_QUEUE_REMAP=RemapAnd"
#

################################################################################################################################
# The defaults.

# Easy BUILD_ROOT selection by setting T variable.
T := 0
# Default T=0 builds into build sub-directory.
build_root.0 := build

# Other values for T build into /tmp/build${T}, which normally mounts a tmpfs.
# The intent is to bypass file-system encryption and/or RAID mirroring. And to reduce wear-and-tear of HDD/SSD/NVMe drives with writes.
BUILD_ROOT := $(or ${BUILD_ROOT},${build_root.${T}},/tmp/build${T})

BUILD := release
TOOLSET := gcc
ASM := 0

################################################################################################################################
# Name of the benchmarks experiment and the number of iterations.
TAG := results
N := 1

################################################################################################################################
# Boiler-plate begin.

override dry_run := $(if $(findstring n,$(firstword -${MAKEFLAGS})),1,0)

################################################################################################################################
# Enable GNU Make jobserver protocol for the recipe programs to request allocating more threads.
J.0 := +
J.1 :=
J := ${J.${dry_run}}

n_cpus := $(or $(subst -j,,$(filter -j%,${MAKEFLAGS})),1)

################################################################################################################################

ifneq (,$(findstring clean,${MAKECMDGOALS}))
override cleaning := 1
override undefine not_cleaning
else
override undefine cleaning
override not_cleaning := 1
include ${BUILD_ROOT}/system_config.mk
endif

################################################################################################################################

SHELL := /bin/bash
.SHELLFLAGS := --norc -o pipefail -e -c

export TIME:=Elapsed time %E, user %Us, system %Ss, CPU %P, RSS %MkB, exit-status %x.\n

# Don't try loading localized messages for anything.
undefine LANG
undefine LANGUAGE
undefine LC_CTYPE
undefine LC_MESSAGES
undefine LC_ALL

comma := ,
empty :=
space := ${empty} ${empty}
space-to-comma = $(subst ${space},${comma},${1})
comma-to-space = $(subst ${comma},${space},${1})

# TOOLSET can be a list of comma-separated values.
toolsets := $(call comma-to-space,${TOOLSET})
mutli_toolset := $(intcmp $(words ${toolsets}),2,,1)

all :
.SECONDEXPANSION :

################################################################################################################################

colors := $(shell printf '\e[%dm ' {91..97} 0)
# c1 := $(word 1, ${colors})
# c2 := $(word 2, ${colors})
# c3 := $(word 3, ${colors})
# c4 := $(word 4, ${colors})
# c5 := $(word 5, ${colors})
# c6 := $(word 6, ${colors})
c7 := $(word 7, ${colors})
c0 := $(word 8, ${colors})

log_src := $(firstword ${MAKEFILE_LIST})
log = $(info ${log_src}: ${c7}${1}${c0})
log_kv = $(let head tail,${1},$(call log,$(head)=$(value $(head)))$(and $(tail),$(call log_kv,$(tail))))

################################################################################################################################
ifeq (,${mutli_toolset}) # Build with a single toolset.
build_dir := ${BUILD_ROOT}/${BUILD}/${TOOLSET}

cxx.gcc := g++
cc.gcc := gcc
ld.gcc := g++
ar.gcc := gcc-ar

cxx.clang := clang++
cc.clang := clang
ld.clang := clang++
ar.clang := ar

cxx.ftlc := ftlc
cc.ftlc := ftlc
ld.ftlc := ftlc
ar.ftlc := ar

# Toolsets which compile sources directly into executables, without intermediate object files.
direct_exe.ftlc := 1

head1 := /bin/awk 'FNR<2'

toolset_family := $(or $(findstring gcc,${TOOLSET}),$(findstring clang,${TOOLSET}),$(findstring ftlc,${TOOLSET}))
toolset_suffix := $(subst ${toolset_family},,${TOOLSET})
toolset_flags = $(or ${${1}.${TOOLSET}},${${1}.${toolset_family}},$(error ${1}.${TOOLSET} is undefined))
toolset_exe = $(or ${${1}.${TOOLSET}},$(and ${${1}.${toolset_family}},${${1}.${toolset_family}}${toolset_suffix}),${2},$(error ${1}.${TOOLSET} is undefined))

CXX := $(call toolset_exe,cxx)
CC := $(call toolset_exe,cc)
LD := $(call toolset_exe,ld)
AR := $(call toolset_exe,ar,ar)

cxxflags.x86_64 := -fcf-protection=none
cxxflags.gcc.x86_64 := -masm=intel
cxxflags.clang.x86_64 := -masm=intel

cxxflags.gcc.asm.1 := -save-temps=obj -fverbose-asm
cxxflags.gcc.debug := -Og -f{stack-protector-all,no-omit-frame-pointer} # -D_GLIBCXX_DEBUG
cxxflags.gcc.release := -O3 -mtune=native -fno-{stack-protector,stack-clash-protection,tree-ch,move-loop-invariants} -falign-functions=64 -DNDEBUG ${cxxflags.gcc.asm.${ASM}}
cxxflags.gcc.sanitize := ${cxxflags.gcc.debug} -fsanitize=thread
cxxflags.gcc.sanitize2 := ${cxxflags.gcc.debug} -fsanitize=undefined,address
cxxflags.gcc := -march=native -f{no-plt,no-math-errno,finite-math-only,message-length=0} -W{all,extra,error,no-maybe-uninitialized} ${cxxflags.gcc.${BUILD}} ${cxxflags.gcc.${uname_m}}
ldflags.gcc.sanitize := ${ldflags.gcc.debug} -fsanitize=thread
ldflags.gcc.sanitize2 := ${ldflags.gcc.debug} -fsanitize=undefined,address
# ldflags.gcc := -fuse-ld=${use-ld.gcc} -Wl,--compress-debug-sections=zstd,-O2,--gc-sections ${ldflags.gcc.${BUILD}}
ldflags.gcc := -g ${use_ld} ${ldflags.gcc.${BUILD}}

# clang-14 for arm doesn't support -march=native.
has_native := $(if $(and $(findstring clang,${CXX}), $(findstring aarch64,${uname_m}), $(shell ${CXX} -march=native -c -xc++ -o/dev/null /dev/null 2>&1)),,1)
cxxflags.clang.debug := -O0 -fstack-protector-all $(and ${has_native},-march=native)
cxxflags.clang.release := -O3 -fno-stack-protector -falign-functions=64 -DNDEBUG $(and ${has_native},-march=native -mtune=native)
cxxflags.clang.sanitize := ${cxxflags.clang.debug} -fsanitize=thread
cxxflags.clang.sanitize2 := ${cxxflags.clang.debug} -fsanitize=undefined,address
cxxflags.clang := -stdlib=libstdc++ -f{no-plt,no-math-errno,finite-math-only,message-length=0} -W{all,extra,error} ${cxxflags.clang.${BUILD}} ${cxxflags.clang.${uname_m}}
# ldflags.clang.debug := -latomic # A work-around for clang bug.
ldflags.clang.sanitize := ${ldflags.clang.debug} -fsanitize=thread
ldflags.clang.sanitize2 := ${ldflags.clang.debug} -fsanitize=undefined,address
ldflags.clang := -g ${use_ld} -stdlib=libstdc++ -latomic ${ldflags.clang.${BUILD}}

# ftlc links static executables and cannot link prebuilt libraries, such as Boost.Test or TBB.
# ftlc doesn't search /usr/include and its libc headers conflict with those in there. Expose the Boost headers only, through a symlink.
# Work-arounds for ftlc-0.4.28 failing to compile Boost headers:
# * BOOST_PARAMETER_DISABLE_MP11_USAGE avoids an error in Boost.Parameter.
# * boost/mpl/assert.hpp uses identifier assert, which conflicts with ftlc's assert macro in NDEBUG builds, unless included first.
boost_symlink.ftlc := ${build_dir}/include/boost
cppflags.ftlc := -isystem ${build_dir}/include -DBOOST_NO_AUTO_PTR -DBOOST_PARAMETER_DISABLE_MP11_USAGE -include boost/mpl/assert.hpp
cxxflags.ftlc.debug := -O0 -fstack-protector-all
cxxflags.ftlc.release := -O3 -mtune=native -fno-stack-protector -DNDEBUG
cxxflags.ftlc.sanitize := ${cxxflags.ftlc.debug} -fsanitize=thread # Not supported as of ftlc-0.4.28, fails with a clear error.
cxxflags.ftlc.sanitize2 := ${cxxflags.ftlc.debug} -fsanitize=undefined # No address sanitizer as of ftlc-0.4.28.
cxxflags.ftlc := -march=native -f{no-plt,no-math-errno,finite-math-only,message-length=0} -W{all,extra,error} ${cxxflags.ftlc.${BUILD}} ${cxxflags.ftlc.${uname_m}}
ldflags.ftlc.sanitize := -fsanitize=thread
ldflags.ftlc.sanitize2 := -fsanitize=undefined
ldflags.ftlc := -g ${ldflags.ftlc.${BUILD}}

# Additional CPPFLAGS, CXXFLAGS, LDLIBS, LDFLAGS can come from the command line, e.g. make CPPFLAGS='-I<my-include-dir>', or from environment variables.
cxxflags := -std=c++14 -pthread -g $(call toolset_flags,cxxflags) ${cxxflags.${uname_m}} ${CXXFLAGS}
cppflags := -Iinclude ${cppflags.${toolset_family}} ${CPPFLAGS}
ldflags := -pthread $(call toolset_flags,ldflags) -Wl,-z,norelro,-z,now,-z,max-page-size=0x200000,-z,common-page-size=0x200000,-z,separate-code,--build-id=none ${LDFLAGS}
ldlibs := -lrt ${LDLIBS}

cppflags.tbb :=
ldlibs.tbb := {-L,'-Wl,-rpath='}/usr/local/lib -ltbb

cppflags.moodycamel := -I..
ldlibs.moodycamel :=

cppflags.xenium := -I../xenium
cxxflags.xenium :=
ldlibs.xenium :=

cppflags.SPSCQueue := -I../SPSCQueue/include
cxxflags.SPSCQueue := -std=c++20 # Wants C++20 features.

recompile := ${build_dir}/.make/recompile
relink := ${build_dir}/.make/relink

# The file, sans directory, produced by compiling $(1).cc: the executable for direct_exe toolsets, the object file otherwise.
direct_exe := ${direct_exe.${toolset_family}}
compiled = ${1}$(if ${direct_exe},,.o)

COMPILE.CXX = ${CXX} -o $@ -c ${cppflags} ${cxxflags} -MD -MP $<
COMPILE.EXE = ${CXX} -o $@ ${cppflags} ${cxxflags} -MD -MP $(ldflags) ${${@F}_src:%=src/%} $(ldlibs)
LINK.EXE = ${LD} -o $@ $(ldflags) $(filter-out ${relink},$^) $(ldlibs)
LINK.SO = ${LD} -o $@ -shared $(ldflags) $(filter-out ${relink},$^) $(ldlibs)
LINK.A = ${AR} rscT $@ $(filter-out ${relink},$^)

# $(call log_kv,MAKEFLAGS dry_run cleaning not_cleaning)
ifneq (,$(findstring n,$(firstword -${MAKEFLAGS})))
# Perform bash parameter expansion when --just-print, for bear.
strip2 = $(shell printf '%q ' ${1})
else
# Unduplicate whitespace.
strip2 = $(strip ${1})
endif

# Boiler-plate end.
################################################################################################################################
# Build targets definitions begin.

exes.ftlc := benchmarks_min # ftlc cannot build benchmarks yet.
exes := tests example $(or ${exes.${toolset_family}},benchmarks_min benchmarks)

test_exes := example tests

################################################################################################################################

example_src := example.cc

################################################################################################################################

tests_src := tests.cc

# ftlc compiles header-only Boost.Test, with the following work-arounds for ftlc-0.4.28:
tests.boost_patched.ftlc := $(patsubst %,${build_dir}/include_patched/boost/test/utils/%.hpp,named_params class_properties)
tests.cppflags.ftlc := -I${build_dir}/include_patched -DBOOST_NO_CXX11_{NOEXCEPT,UNIFIED_INITIALIZATION_SYNTAX} -DSI_TIMER=-2 -D_POSIX_SPIN_LOCKS=200809L -DBOOST_TEST_MODULE=atomic_queue -include boost/test/included/unit_test.hpp
tests.ldlibs.ftlc := -pthread

${build_dir}/$(call compiled,tests) : private cppflags += $(or ${tests.cppflags.${toolset_family}},-DBOOST_TEST_DYN_LINK=1)
${build_dir}/$(call compiled,tests) : ${tests.boost_patched.${toolset_family}}
${build_dir}/tests : private ldlibs += $(or ${tests.ldlibs.${toolset_family}},-lboost_unit_test_framework)

################################################################################################################################

benchmarks_src := benchmarks.cc cpu_base_frequency.cc huge_pages.cc
${build_dir}/$(call compiled,benchmarks) : private cppflags += ${cppflags.tbb} ${cppflags.moodycamel} ${cppflags.xenium} ${cppflags.SPSCQueue}
${build_dir}/$(call compiled,benchmarks) : private cxxflags += ${cxxflags.tbb} ${cxxflags.moodycamel} ${cxxflags.xenium} ${cxxflags.SPSCQueue}
${build_dir}/benchmarks : private ldlibs += ${ldlibs.tbb} ${ldlibs.moodycamel} ${ldlibs.xenium} -ldl

################################################################################################################################

benchmarks_min_src := benchmarks_min.cc cpu_base_frequency.cc huge_pages.cc
${build_dir}/benchmarks_min : private ldlibs += -ldl

# Build targets definitions end.
################################################################################################################################
# Boiler-plate begin.

all : ${exes}

${exes} : % : ${build_dir}/%
.PHONY : ${exes}

auto_generated_header_d :=

################################################################################################################################

ifdef direct_exe

# One compiler invocation with all the sources produces the executable and one .d file for all the sources.
${exes:%=${build_dir}/%} : ${build_dir}/% : ${recompile} ${relink} | $$(dir $$@)
	${J}$(call strip2,${COMPILE.EXE})

define EXE_TARGET
${build_dir}/${1} : $(patsubst %.cc,src/%.cc,${${1}_src})
auto_generated_header_d += ${build_dir}/${1}.d
endef

else

# Link .o files into an executable.
${exes:%=${build_dir}/%} : ${build_dir}/% : ${relink} | $$(dir $$@)
	${J}$(call strip2,${LINK.EXE})

define EXE_TARGET
${build_dir}/${1} : $(patsubst %.cc,${build_dir}/%.o,${${1}_src})
auto_generated_header_d += $(patsubst %.cc,${build_dir}/%.d,${${1}_src})
endef

endif # direct_exe

$(foreach exe,${exes},$(eval $(call EXE_TARGET,${exe})))
# for t in gcc gcc clang clang; do make -C ~/src/atomic_queue -rj$(($(nproc)/2)) BUILD=debug TOOLSET=$t; done

################################################################################################################################

${build_dir}/%.so : cxxflags += -fPIC
${build_dir}/%.so : ${relink} | $$(dir $$@)
	${J}$(call strip2,${LINK.SO})

${build_dir}/%.a : ${relink} | $$(dir $$@)
	${J}$(call strip2,${LINK.A})

${build_dir}/%.o : src/%.cc ${recompile} | $$(dir $$@)
	${J}$(call strip2,${COMPILE.CXX})

################################################################################################################################
# Compiler and linker options tracking.

ver = "$(shell ${1} --version | ${head1})"

# Trigger recompilation when compiler environment change.
${recompile} : private print := printf "%s\n" $(call strip2,$(call ver,${CXX}) ${cppflags} ${cxxflags} ${cppflags.tbb} ${cppflags.moodycamel} ${cppflags.xenium} ${cxxflags.tbb} ${cxxflags.moodycamel} ${cxxflags.xenium} ${ASM})

# Trigger relink when linker environment change.
${relink} : private print := printf "%s\n" $(call strip2,$(call ver,${LD}) ${ldflags} ${ldlibs} ${ldlibs.tbb} ${ldlibs.moodycamel} ${ldlibs.xenium})

${recompile} ${relink} : ${build_dir}/.make/% : $$(shell /bin/cmp --quiet $$@ <($${print}) || echo update_env_txt) | $$(dir $$@)
	${print} > $@

# For ftlc, create Boost symlink prior to compiling anything.
${recompile} : | ${boost_symlink.${toolset_family}}
${build_dir}/include/boost : | $$(dir $$@)
	ln -sfn /usr/include/boost $@

${build_dir}/include_patched/boost/test/utils/%.hpp : /usr/include/boost/test/utils/%.hpp scripts/ftlc_boost_test.sed | $$(dir $$@)
	sed -E -f scripts/ftlc_boost_test.sed $< > $@

# cd ~/src/atomic_queue; make -r clean; set -x; make -rj8; make -rj8; make -rj8 CPPFLAGS=-DXYZ=1; make -rj8 CPPFLAGS=-DXYZ=1; make -rj8; make -rj8; make -rj8 LDLIBS=-lrt; make -rj8 LDLIBS=-lrt; make -rj8; make -rj8

################################################################################################################################

new_filename = $(shell date "+${TAG}.%Y%m%dT%H%M%S.${TOOLSET}.$$(nproc)")

define run_benchmarks_cmd
{ for((i=1;i<=${N};++i)); do printf "\n%(%F %T)T [$$i/${N}] "; ${chrt_fifo} time -f '${TIME}' $<; echo; done; } |& tee -i $@
endef

define log_result_path
@printf "%(%F %T)T $@ saved \e[32m$(abspath $<)\e[0m\n\n"
endef

results/benchmarks.%.txt : ${build_dir}/benchmarks | $$(dir $$@)
	${run_benchmarks_cmd}

results/benchmarks_min.%.txt : ${build_dir}/benchmarks_min | $$(dir $$@)
	${run_benchmarks_cmd}

perf/%.txt : ${build_dir}/benchmarks | $$(dir $$@)
	{ printf "\n%(%F %T)T "; ${chrt_fifo} perf stat -dd $< ; echo; } |& tee -i $@

.PRECIOUS : perf/%.txt results/%.txt # Don't delete these on error.

run_benchmarks_n : results/benchmarks.$${new_filename}.${N}.txt
	${log_result_path}

run_benchmarks_min_n : results/benchmarks_min.$${new_filename}.${N}.txt
	${log_result_path}

run_benchmarks_perf : perf/$${new_filename}.txt
	${log_result_path}

run_benchmarks_min_quick : ${build_dir}/benchmarks_min
	@echo -n "$@ "; set -x; AQB=1 ${chrt_fifo} taskset -c 4-7 time -f '${TIME}' $<

run_benchmarks_quick : ${build_dir}/benchmarks
	@echo -n "$@ "; set -x; AQB=1 ${chrt_fifo} taskset -c 4-7 time -f '${TIME}' $<

# GitHub runners have 4 CPUs.
# https://docs.github.com/en/actions/how-tos/write-workflows/choose-where-workflows-run/choose-the-runner-for-a-job#standard-github-hosted-runners-for-public-repositories
run_benchmarks_ci : ${build_dir}/benchmarks_min
	${chrt_fifo} taskset -c 0-3 time -f '${TIME}' $< 2>&1

run_tests : ${build_dir}/tests
	$< --log_level=unit_scope --report_level=short

run_% : ${build_dir}/% force
	$<

# Build tests in parallel, but execute serially.
run_ci : ${test_exes}
	${MAKE} -j1 ${test_exes:%=run_%}

compile_commands compile_commands.json TAGS :
	bear -- ${MAKE} -R --always-make --no-print-directory all

make_commands.txt :
	${MAKE} -R --always-make --dry-run --no-print-directory | tee $@

# https://github.com/rizsotto/Bear/issues/284
# make -RC ~/src/atomic_queue T=1 TAGS2
bear2 := ~/.local/bin/bear
TAGS2 : make_commands.txt
	rm -f compile_commands.json
	${bear2} parse-sh < $< | ${bear2} semantic --input -

clean :
	rm -rf ${build_dir}

distclean :
	rm -rf ${BUILD_ROOT} compile_commands.json make_commands.txt

versions:
	-@${MAKE} --version | ${head1}
	-@${CXX} --version | ${head1}

${build_dir}/ : | ${build_dir}/.make/ ; # The prerequisite creates the target here.

env2 : env

ifdef not_cleaning # Not cleanining.

asm_throughput : private symbol_regex = '::throughput_(consumer|producer).+atomic_queue::AtomicQueue[B]?[2]?<'
asm_latency : private symbol_regex = '::ping_pong_(receiver|sender).+atomic_queue::AtomicQueue[B]?[2]?<'
asm_tests : private symbol_regex = 'q_was_size'

asm_throughput.o := ${build_dir}/$(call compiled,benchmarks)
asm_latency.o := ${build_dir}/$(call compiled,benchmarks)
asm_tests.o := ${build_dir}/$(call compiled,tests)

util_sh := scripts/util.sh
asm_% : $${$$@.o} ${util_sh} $$(if $${symbol_regex},force,$$(error $$@ is not defined))
	source ${util_sh} && disassemble-symbol ${symbol_regex} $<


-include $(sort ${auto_generated_header_d}) # Remove duplicates and include.
endif # Not cleanining.

.PHONY : update_env_txt env versions run_benchmarks_quick run_benchmarks_min_quick clean distclean all compile_commands compile_commands.json make_commands.txt TAGS TAGS2 run_tests run_benchmarks_n run_benchmarks_perf env2 run_ci run_benchmarks_ci

endif # Build with a single toolset.

################################################################################################################################

ifdef not_cleaning # Not cleanining.

${BUILD_ROOT}/system_config.mk : scripts/util.sh | $$(dir $$@)
	source $< && create_system_config_mk > $@

endif # Not cleanining.

################################################################################################################################

%/ :
	mkdir -p $@

env :
	uname --all; echo
	nproc; echo
	ulimit -Ha; echo
	ulimit -Sa; echo
	env | sort --ignore-case; echo

# Prerequisites of .PHONY are always interpreted as literal target names, never as patterns (even if they contain ‘%’ characters). To always rebuild a pattern rule consider using a "force target".
# If a rule has no prerequisites or recipe, and the target of the rule is a nonexistent file, then make imagines this target to have been updated whenever its rule is run. This implies that all targets depending on this one will always have their recipe run.
force :

# Tell make to never consider updating any of these:
Makefile :;
scripts/% :;
include/% :;
src/% :;
%.d :;

.SUFFIXES : # Disable the built-in GNU Make rules. make -R is still more efficient.
.DELETE_ON_ERROR :
.SECONDARY :

################################################################################################################################
ifdef has_system_config

targets := $(or ${MAKECMDGOALS},${.DEFAULT_GOAL})

timestamp_usec = $(shell printf "%.0f" $${EPOCHREALTIME}e+6)
t0 := ${timestamp_usec}

################################################################################################################################
ifneq (,${mutli_toolset}) # Parallelize building with multiple toolsets.

$(call log,Make targets "${targets}" with toolsets "${toolsets}" in parallel using up to ${n_cpus} CPUs.)
$(intcmp ${MAKELEVEL},1,$(call log_kv,BUILD_ROOT))

# These apply to sub-makes only.
export with-toolset-submake=1
GNUMAKEFLAGS += --no-print-directory --output-sync=target

with-toolset-% :
	${MAKE} TOOLSET=$* ${MAKECMDGOALS}

# The last-resort rule. Must be the last in the Makefile.
% : ${toolsets:%=with-toolset-%}
	@printf "${log_src}: ${c7}Made targets \"%s\" with $(words ${toolsets}) toolsets ${TOOLSET} in %'.6f seconds.${c0}\n" "${targets}" "$$((${timestamp_usec} - ${t0}))"e-6

################################################################################################################################
else # Parallelize building with multiple toolsets.

all :; @:

ifndef with-toolset-submake
$(call log,Build targets "${targets}" with ${TOOLSET} using up to ${n_cpus} CPUs.)
# $(intcmp ${MAKELEVEL},1,$(call log_kv,BUILD_ROOT))
endif

endif # Parallelize building with multiple toolsets.
################################################################################################################################

endif # has_system_config
################################################################################################################################

# Local Variables:
# compile-command: "/bin/time make -C ~/src/atomic_queue -Rj$(($(nproc)/2)) TOOLSET=gcc-14 BUILD=debug run_tests"
# End:
