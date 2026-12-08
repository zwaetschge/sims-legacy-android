# libsimsrecomp.so: clean-room Win32 runtime + native Vulkan x86-32->ARM64 bridge
# + Cranelift Lazy JIT (and optional Self-Build AOT C objects with Lazy-JIT fallback).
cmake_minimum_required(VERSION 3.22)
project(simsrecomp C CXX)

set(SIMS_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
option(SIMS_LAZY_JIT "Build 100% clean-room Lazy-JIT arm64 library (zero generated C)" ON)
set(SIMS_JIT_LIB "" CACHE FILEPATH "path to arm64 libacjit.a")
set(GEN_DIR "" CACHE PATH "optional directory of user-generated AOT recomp_*.c files")

file(GLOB RT_SOURCES CONFIGURE_DEPENDS ${SIMS_ROOT}/runtime/src/*.c)
set(VK32_SOURCE ${SIMS_ROOT}/gfx/vk32/vk32_bridge.c)

set(COMMON_DEFS
    RECOMP_STRICT_ICALL
    RECOMP_X87_WINDOW
    "RECOMP_TLS=__thread"
    RECOMP_CPU_STRUCT
    RECOMP_CPU_TLS_SLOT=2
    RECOMP_FAST_DISPATCH
    AC_LAZY_JIT
)

# Android 15+ 16-KiB ELF page alignment + ARMv8.0-A baseline compatibility (-moutline-atomics)
add_link_options("-Wl,-z,max-page-size=16384")

set(ADRENO_DIR "")
if(EXISTS ${SIMS_ROOT}/third_party/libadrenotools/CMakeLists.txt)
    set(ADRENO_DIR ${SIMS_ROOT}/third_party/libadrenotools)
    add_subdirectory(${ADRENO_DIR} adrenotools)
endif()

set(AOT_OBJS "")
if(NOT SIMS_LAZY_JIT AND GEN_DIR AND EXISTS ${GEN_DIR})
    file(GLOB GEN_SOURCES CONFIGURE_DEPENDS ${GEN_DIR}/recomp_*.c)
    if(GEN_SOURCES)
        add_library(sims_guest OBJECT ${GEN_SOURCES})
        target_include_directories(sims_guest PRIVATE ${SIMS_ROOT}/third_party/recomp32 ${GEN_DIR})
        target_compile_definitions(sims_guest PRIVATE ${COMMON_DEFS} RECOMP_LOCAL_REGS RECOMP_FAST_CALLS "RECOMP_MEM_QUAL=")
        target_compile_options(sims_guest PRIVATE -O1 -march=armv8-a -moutline-atomics -fno-stack-protector -w -fwrapv -fno-strict-aliasing -ffp-contract=off -g0 -fvisibility=hidden
            -fno-unwind-tables -fno-asynchronous-unwind-tables -include ${SIMS_ROOT}/runtime/include/guest_prelude.h)
        set_property(TARGET sims_guest PROPERTY POSITION_INDEPENDENT_CODE ON)
        set(AOT_OBJS $<TARGET_OBJECTS:sims_guest>)
    endif()
endif()

add_library(simsrecomp SHARED
    ${CMAKE_CURRENT_SOURCE_DIR}/jni_main.c
    ${CMAKE_CURRENT_SOURCE_DIR}/vk_driver.cpp
    ${RT_SOURCES}
    ${VK32_SOURCE}
    ${AOT_OBJS}
)
target_include_directories(simsrecomp PRIVATE
    ${SIMS_ROOT}/runtime/include
    ${SIMS_ROOT}/third_party/recomp32
)
target_compile_definitions(simsrecomp PRIVATE ${COMMON_DEFS})
if(ADRENO_DIR)
    target_compile_definitions(simsrecomp PRIVATE SIMS_ADRENOTOOLS)
    target_link_libraries(simsrecomp PRIVATE adrenotools)
    target_link_options(simsrecomp PRIVATE "-Wl,--exclude-libs,libadrenotools.a:liblinkernsbypass.a")
endif()

# ARMv8.0-A baseline (-march=armv8-a -moutline-atomics): safe on Snapdragon 835/845/665/680/710
# while automatically using LSE atomics on ARMv8.1+ SoCs.
target_compile_options(simsrecomp PRIVATE
    -O2 -march=armv8-a -moutline-atomics -fno-stack-protector -g
    -Wall -Wno-unused-parameter -Wno-missing-field-initializers
    -fno-strict-aliasing -fsigned-char
)
target_link_libraries(simsrecomp PRIVATE ${SIMS_JIT_LIB} vulkan aaudio log android m)
target_link_options(simsrecomp PRIVATE "-Wl,-z,max-page-size=16384")
set_target_properties(simsrecomp PROPERTIES LINKER_LANGUAGE CXX)
