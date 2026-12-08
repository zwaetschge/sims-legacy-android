# Linux x86-64 Lazy JIT host for The Sims Legacy Collection (Sims.exe -> native Vulkan on Lavapipe/Xvfb).
cmake_minimum_required(VERSION 3.18)
project(simshost C)
set(SIMS_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(SIMS_JIT_LIB "" CACHE FILEPATH "path to libacjit.a (x86-32 -> x86-64 Cranelift Lazy JIT)")

file(GLOB RT_SOURCES CONFIGURE_DEPENDS ${SIMS_ROOT}/runtime/src/*.c)
set(COMMON_DEFS RECOMP_STRICT_ICALL RECOMP_X87_WINDOW "RECOMP_TLS=__thread" RECOMP_CPU_STRUCT RECOMP_FAST_DISPATCH AC_LAZY_JIT)

add_executable(simshost
  ${SIMS_ROOT}/host/main_host.c
  ${SIMS_ROOT}/gfx/vk32/vk32_bridge.c
  ${RT_SOURCES}
)
target_include_directories(simshost PRIVATE
  ${SIMS_ROOT}/runtime/include
  ${SIMS_ROOT}/third_party/recomp32
)
target_compile_definitions(simshost PRIVATE ${COMMON_DEFS})
target_compile_options(simshost PRIVATE -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -fno-strict-aliasing -fsigned-char)
find_library(X11LIB X11 REQUIRED)
target_link_libraries(simshost PRIVATE ${SIMS_JIT_LIB} ${X11LIB} pthread m dl)
