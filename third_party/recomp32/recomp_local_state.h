/*
 * recomp_local_state.h - switch lifted function bodies to their local copies of the
 * state pointer and the guest memory base (RECOMP_LOCAL_STATE, see recomp_types.h).
 *
 * Include this AFTER the last inline helper function a translation unit defines:
 * helpers have no such locals and keep the global forms they were parsed with.
 */
#if defined(RECOMP_LOCAL_STATE) && defined(RECOMP_GENERATED_CODE) && defined(RECOMP_CPU_STRUCT) && !defined(RECOMP_LOCAL_STATE_ON)
#define RECOMP_LOCAL_STATE_ON
#undef RECOMP_CPU
#define RECOMP_CPU _cpu
#ifndef RECOMP_FLAT_MEMORY
#undef ADDR
#define ADDR(va) ((uintptr_t)(uint32_t)(va) + _mb)
#endif
#endif
