/*
 * recomp_simd.h - the SSE register file and helpers behind tools/lift/simd32.py.
 *
 * Included by recomp_types.h. One V128 type serves both register files: an
 * MMX operand is a V128 whose high quadword is ignored, so every packed
 * integer op is written once and works at 64 or 128 bits.
 *
 * Memory goes through ADDR() like every other lifted access, with memcpy so an
 * unaligned m128 (movups) is fine and no host alignment rule is assumed -- the
 * same code has to compile for ARM64, where the guest image is not at its VA.
 */
#ifndef RECOMP_SIMD_H
#define RECOMP_SIMD_H
#include <stdint.h>
#include <string.h>
#include <math.h>

#ifndef RECOMP_V128_DEFINED                  /* RECOMP_CPU_STRUCT defines it for its state object */
#if defined(__clang__) || defined(__GNUC__)
typedef float    recomp_v4f32 __attribute__((vector_size(16)));
typedef double   recomp_v2f64 __attribute__((vector_size(16)));
typedef uint32_t recomp_v4u32 __attribute__((vector_size(16)));
typedef int32_t  recomp_v4i32 __attribute__((vector_size(16)));
typedef uint64_t recomp_v2u64 __attribute__((vector_size(16)));
typedef int64_t  recomp_v2i64 __attribute__((vector_size(16)));
typedef uint16_t recomp_v8u16 __attribute__((vector_size(16)));
typedef int16_t  recomp_v8i16 __attribute__((vector_size(16)));
typedef uint8_t  recomp_v16u8 __attribute__((vector_size(16)));
typedef int8_t   recomp_v16i8 __attribute__((vector_size(16)));
#endif
typedef union {
    float    f32[4];
    double   f64[2];
    uint8_t  u8[16];
    int8_t   i8[16];
    uint16_t u16[8];
    int16_t  i16[8];
    uint32_t u32[4];
    int32_t  i32[4];
    uint64_t u64[2];
    int64_t  i64[2];
#if defined(__clang__) || defined(__GNUC__)
    recomp_v4f32 vf32;
    recomp_v2f64 vf64;
    recomp_v4u32 vu32;
    recomp_v4i32 vi32;
    recomp_v2u64 vu64;
    recomp_v2i64 vi64;
    recomp_v8u16 vu16;
    recomp_v8i16 vi16;
    recomp_v16u8 vu8;
    recomp_v16i8 vi8;
#endif
} V128;
#endif

#ifndef RECOMP_CPU_STRUCT
extern RECOMP_TLS V128     g_xmm[8];
extern RECOMP_TLS uint32_t g_mxcsr;          /* only the rounding field (bits 13-14) is honoured */
#endif

static inline V128 v128_q(uint64_t q) {
#if defined(__clang__) || defined(__GNUC__)
    V128 v; v.vu64 = (recomp_v2u64){ q, 0 }; return v;
#else
    V128 v; v.u64[0] = q; v.u64[1] = 0; return v;
#endif
}
static inline V128 v128_d(uint32_t d) {
#if defined(__clang__) || defined(__GNUC__)
    V128 v; v.vu32 = (recomp_v4u32){ d, 0, 0, 0 }; return v;
#else
    V128 v; memset(&v, 0, sizeof v); v.u32[0] = d; return v;
#endif
}

/* Native 128-bit vector primitives for Clang/GCC (compiles straight to ARM64 NEON / x86 SSE). */
#if defined(__clang__)
#define RECOMP_VOP_PS(d, s, op)          ((V128){ .vf32 = (d).vf32 op (s).vf32 })
#define RECOMP_VOP_PD(d, s, op)          ((V128){ .vf64 = (d).vf64 op (s).vf64 })
#define RECOMP_VLOGIC(d, s, op)          ((V128){ .vu64 = (d).vu64 op (s).vu64 })
#define RECOMP_VANDN(d, s)               ((V128){ .vu64 = ~(d).vu64 & (s).vu64 })
#define RECOMP_SHUFPS(d, s, a, b, c, e)  ((V128){ .vf32 = __builtin_shufflevector((d).vf32, (s).vf32, (a), (b), 4 + (c), 4 + (e)) })
#define RECOMP_UNPCKLPS(d, s)            ((V128){ .vf32 = __builtin_shufflevector((d).vf32, (s).vf32, 0, 4, 1, 5) })
#define RECOMP_UNPCKHPS(d, s)            ((V128){ .vf32 = __builtin_shufflevector((d).vf32, (s).vf32, 2, 6, 3, 7) })
#define RECOMP_PSHUFD(s, a, b, c, e)     ((V128){ .vu32 = __builtin_shufflevector((s).vu32, (s).vu32, (a), (b), (c), (e)) })
#define RECOMP_SHUFPD(d, s, a, b)        ((V128){ .vu64 = __builtin_shufflevector((d).vu64, (s).vu64, (a), 2 + (b)) })
#define RECOMP_CVTDQ2PS(s)               ((V128){ .vf32 = __builtin_convertvector((s).vi32, recomp_v4f32) })
#define RECOMP_RCPPS(s)                  ((V128){ .vf32 = (recomp_v4f32){ 1.0f, 1.0f, 1.0f, 1.0f } / (s).vf32 })
#define RECOMP_VMINPS(d, s) ({ V128 _md = (d), _ms = (s); recomp_v4u32 _m = (recomp_v4u32)(_md.vf32 < _ms.vf32); (V128){ .vu32 = (_md.vu32 & _m) | (_ms.vu32 & ~_m) }; })
#define RECOMP_VMAXPS(d, s) ({ V128 _md = (d), _ms = (s); recomp_v4u32 _m = (recomp_v4u32)(_md.vf32 > _ms.vf32); (V128){ .vu32 = (_md.vu32 & _m) | (_ms.vu32 & ~_m) }; })
#define RECOMP_VMINPD(d, s) ({ V128 _md = (d), _ms = (s); recomp_v2u64 _m = (recomp_v2u64)(_md.vf64 < _ms.vf64); (V128){ .vu64 = (_md.vu64 & _m) | (_ms.vu64 & ~_m) }; })
#define RECOMP_VMAXPD(d, s) ({ V128 _md = (d), _ms = (s); recomp_v2u64 _m = (recomp_v2u64)(_md.vf64 > _ms.vf64); (V128){ .vu64 = (_md.vu64 & _m) | (_ms.vu64 & ~_m) }; })
#define RECOMP_VCMPPS_eq(a, b)    ((V128){ .vu32 = (recomp_v4u32)((a).vf32 == (b).vf32) })
#define RECOMP_VCMPPS_lt(a, b)    ((V128){ .vu32 = (recomp_v4u32)((a).vf32 <  (b).vf32) })
#define RECOMP_VCMPPS_le(a, b)    ((V128){ .vu32 = (recomp_v4u32)((a).vf32 <= (b).vf32) })
#define RECOMP_VCMPPS_unord(a, b) ((V128){ .vu32 = (recomp_v4u32)((a).vf32 != (a).vf32) | (recomp_v4u32)((b).vf32 != (b).vf32) })
#define RECOMP_VCMPPS_neq(a, b)   ((V128){ .vu32 = ~(recomp_v4u32)((a).vf32 == (b).vf32) })
#define RECOMP_VCMPPS_nlt(a, b)   ((V128){ .vu32 = ~(recomp_v4u32)((a).vf32 <  (b).vf32) })
#define RECOMP_VCMPPS_nle(a, b)   ((V128){ .vu32 = ~(recomp_v4u32)((a).vf32 <= (b).vf32) })
#define RECOMP_VCMPPS_ord(a, b)   ((V128){ .vu32 = ~((recomp_v4u32)((a).vf32 != (a).vf32) | (recomp_v4u32)((b).vf32 != (b).vf32)) })
#define RECOMP_VCMPPD_eq(a, b)    ((V128){ .vu64 = (recomp_v2u64)((a).vf64 == (b).vf64) })
#define RECOMP_VCMPPD_lt(a, b)    ((V128){ .vu64 = (recomp_v2u64)((a).vf64 <  (b).vf64) })
#define RECOMP_VCMPPD_le(a, b)    ((V128){ .vu64 = (recomp_v2u64)((a).vf64 <= (b).vf64) })
#define RECOMP_VCMPPD_unord(a, b) ((V128){ .vu64 = (recomp_v2u64)((a).vf64 != (a).vf64) | (recomp_v2u64)((b).vf64 != (b).vf64) })
#define RECOMP_VCMPPD_neq(a, b)   ((V128){ .vu64 = ~(recomp_v2u64)((a).vf64 == (b).vf64) })
#define RECOMP_VCMPPD_nlt(a, b)   ((V128){ .vu64 = ~(recomp_v2u64)((a).vf64 <  (b).vf64) })
#define RECOMP_VCMPPD_nle(a, b)   ((V128){ .vu64 = ~(recomp_v2u64)((a).vf64 <= (b).vf64) })
#define RECOMP_VCMPPD_ord(a, b)   ((V128){ .vu64 = ~((recomp_v2u64)((a).vf64 != (a).vf64) | (recomp_v2u64)((b).vf64 != (b).vf64)) })
#define RECOMP_PSRLDQ(d, k) ({ \
    V128 _rd = (d); \
    recomp_v16u8 _z = {0}; \
    (V128){ .vu8 = __builtin_shufflevector(_rd.vu8, _z, \
        (k)+0<16?(k)+0:16, (k)+1<16?(k)+1:16, (k)+2<16?(k)+2:16, (k)+3<16?(k)+3:16, \
        (k)+4<16?(k)+4:16, (k)+5<16?(k)+5:16, (k)+6<16?(k)+6:16, (k)+7<16?(k)+7:16, \
        (k)+8<16?(k)+8:16, (k)+9<16?(k)+9:16, (k)+10<16?(k)+10:16, (k)+11<16?(k)+11:16, \
        (k)+12<16?(k)+12:16, (k)+13<16?(k)+13:16, (k)+14<16?(k)+14:16, (k)+15<16?(k)+15:16) }; })
#define RECOMP_PSLLDQ(d, k) ({ \
    V128 _rd = (d); \
    recomp_v16u8 _z = {0}; \
    (V128){ .vu8 = __builtin_shufflevector(_z, _rd.vu8, \
        0>=(k)?16+0-(k):0, 1>=(k)?16+1-(k):0, 2>=(k)?16+2-(k):0, 3>=(k)?16+3-(k):0, \
        4>=(k)?16+4-(k):0, 5>=(k)?16+5-(k):0, 6>=(k)?16+6-(k):0, 7>=(k)?16+7-(k):0, \
        8>=(k)?16+8-(k):0, 9>=(k)?16+9-(k):0, 10>=(k)?16+10-(k):0, 11>=(k)?16+11-(k):0, \
        12>=(k)?16+12-(k):0, 13>=(k)?16+13-(k):0, 14>=(k)?16+14-(k):0, 15>=(k)?16+15-(k):0) }; })
#else
#define RECOMP_VOP_PS(d, s, op) ({ V128 _vd=(d),_vs=(s); _vd.f32[0]=_vd.f32[0] op _vs.f32[0]; _vd.f32[1]=_vd.f32[1] op _vs.f32[1]; _vd.f32[2]=_vd.f32[2] op _vs.f32[2]; _vd.f32[3]=_vd.f32[3] op _vs.f32[3]; _vd; })
#define RECOMP_VOP_PD(d, s, op) ({ V128 _vd=(d),_vs=(s); _vd.f64[0]=_vd.f64[0] op _vs.f64[0]; _vd.f64[1]=_vd.f64[1] op _vs.f64[1]; _vd; })
#define RECOMP_VLOGIC(d, s, op) ({ V128 _vd=(d),_vs=(s); _vd.u64[0]=_vd.u64[0] op _vs.u64[0]; _vd.u64[1]=_vd.u64[1] op _vs.u64[1]; _vd; })
#define RECOMP_VANDN(d, s)      ({ V128 _vd=(d),_vs=(s); _vd.u64[0]=~_vd.u64[0]&_vs.u64[0]; _vd.u64[1]=~_vd.u64[1]&_vs.u64[1]; _vd; })
#define RECOMP_SHUFPS(d, s, a, b, c, e) ({ V128 _vd=(d),_vs=(s),_vr; _vr.u32[0]=_vd.u32[a]; _vr.u32[1]=_vd.u32[b]; _vr.u32[2]=_vs.u32[c]; _vr.u32[3]=_vs.u32[e]; _vr; })
#define RECOMP_UNPCKLPS(d, s)           ({ V128 _vd=(d),_vs=(s),_vr; _vr.u32[0]=_vd.u32[0]; _vr.u32[1]=_vs.u32[0]; _vr.u32[2]=_vd.u32[1]; _vr.u32[3]=_vs.u32[1]; _vr; })
#define RECOMP_UNPCKHPS(d, s)           ({ V128 _vd=(d),_vs=(s),_vr; _vr.u32[0]=_vd.u32[2]; _vr.u32[1]=_vs.u32[2]; _vr.u32[2]=_vd.u32[3]; _vr.u32[3]=_vs.u32[3]; _vr; })
#define RECOMP_PSHUFD(s, a, b, c, e)    ({ V128 _vs=(s),_vr; _vr.u32[0]=_vs.u32[a]; _vr.u32[1]=_vs.u32[b]; _vr.u32[2]=_vs.u32[c]; _vr.u32[3]=_vs.u32[e]; _vr; })
#define RECOMP_SHUFPD(d, s, a, b)       ({ V128 _vd=(d),_vs=(s),_vr; _vr.u64[0]=_vd.u64[a]; _vr.u64[1]=_vs.u64[b]; _vr; })
#define RECOMP_CVTDQ2PS(s) ({ V128 _vs=(s),_vr; for(int _i=0;_i<4;_i++) _vr.f32[_i]=(float)_vs.i32[_i]; _vr; })
#define RECOMP_RCPPS(s)    ({ V128 _vs=(s),_vr; for(int _i=0;_i<4;_i++) _vr.f32[_i]=1.0f/_vs.f32[_i]; _vr; })
#define RECOMP_VMINPS(d, s) ({ V128 _vd=(d),_vs=(s); for(int _i=0;_i<4;_i++) _vd.f32[_i]=(_vd.f32[_i]<_vs.f32[_i])?_vd.f32[_i]:_vs.f32[_i]; _vd; })
#define RECOMP_VMAXPS(d, s) ({ V128 _vd=(d),_vs=(s); for(int _i=0;_i<4;_i++) _vd.f32[_i]=(_vd.f32[_i]>_vs.f32[_i])?_vd.f32[_i]:_vs.f32[_i]; _vd; })
#define RECOMP_VMINPD(d, s) ({ V128 _vd=(d),_vs=(s); for(int _i=0;_i<2;_i++) _vd.f64[_i]=(_vd.f64[_i]<_vs.f64[_i])?_vd.f64[_i]:_vs.f64[_i]; _vd; })
#define RECOMP_VMAXPD(d, s) ({ V128 _vd=(d),_vs=(s); for(int _i=0;_i<2;_i++) _vd.f64[_i]=(_vd.f64[_i]>_vs.f64[_i])?_vd.f64[_i]:_vs.f64[_i]; _vd; })
#define RECOMP_VCMPPS_eq(a, b)    ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<4;_i++) _vr.u32[_i]=(_va.f32[_i]==_vb.f32[_i])?0xFFFFFFFFu:0; _vr; })
#define RECOMP_VCMPPS_lt(a, b)    ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<4;_i++) _vr.u32[_i]=(_va.f32[_i]<_vb.f32[_i])?0xFFFFFFFFu:0; _vr; })
#define RECOMP_VCMPPS_le(a, b)    ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<4;_i++) _vr.u32[_i]=(_va.f32[_i]<=_vb.f32[_i])?0xFFFFFFFFu:0; _vr; })
#define RECOMP_VCMPPS_unord(a, b) ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<4;_i++) _vr.u32[_i]=(_va.f32[_i]!=_va.f32[_i]||_vb.f32[_i]!=_vb.f32[_i])?0xFFFFFFFFu:0; _vr; })
#define RECOMP_VCMPPS_neq(a, b)   ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<4;_i++) _vr.u32[_i]=!(_va.f32[_i]==_vb.f32[_i])?0xFFFFFFFFu:0; _vr; })
#define RECOMP_VCMPPS_nlt(a, b)   ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<4;_i++) _vr.u32[_i]=!(_va.f32[_i]<_vb.f32[_i])?0xFFFFFFFFu:0; _vr; })
#define RECOMP_VCMPPS_nle(a, b)   ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<4;_i++) _vr.u32[_i]=!(_va.f32[_i]<=_vb.f32[_i])?0xFFFFFFFFu:0; _vr; })
#define RECOMP_VCMPPS_ord(a, b)   ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<4;_i++) _vr.u32[_i]=!(_va.f32[_i]!=_va.f32[_i]||_vb.f32[_i]!=_vb.f32[_i])?0xFFFFFFFFu:0; _vr; })
#define RECOMP_VCMPPD_eq(a, b)    ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<2;_i++) _vr.u64[_i]=(_va.f64[_i]==_vb.f64[_i])?~(uint64_t)0:0; _vr; })
#define RECOMP_VCMPPD_lt(a, b)    ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<2;_i++) _vr.u64[_i]=(_va.f64[_i]<_vb.f64[_i])?~(uint64_t)0:0; _vr; })
#define RECOMP_VCMPPD_le(a, b)    ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<2;_i++) _vr.u64[_i]=(_va.f64[_i]<=_vb.f64[_i])?~(uint64_t)0:0; _vr; })
#define RECOMP_VCMPPD_unord(a, b) ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<2;_i++) _vr.u64[_i]=(_va.f64[_i]!=_va.f64[_i]||_vb.f64[_i]!=_vb.f64[_i])?~(uint64_t)0:0; _vr; })
#define RECOMP_VCMPPD_neq(a, b)   ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<2;_i++) _vr.u64[_i]=!(_va.f64[_i]==_vb.f64[_i])?~(uint64_t)0:0; _vr; })
#define RECOMP_VCMPPD_nlt(a, b)   ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<2;_i++) _vr.u64[_i]=!(_va.f64[_i]<_vb.f64[_i])?~(uint64_t)0:0; _vr; })
#define RECOMP_VCMPPD_nle(a, b)   ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<2;_i++) _vr.u64[_i]=!(_va.f64[_i]<=_vb.f64[_i])?~(uint64_t)0:0; _vr; })
#define RECOMP_VCMPPD_ord(a, b)   ({ V128 _va=(a),_vb=(b),_vr; for(int _i=0;_i<2;_i++) _vr.u64[_i]=!(_va.f64[_i]!=_va.f64[_i]||_vb.f64[_i]!=_vb.f64[_i])?~(uint64_t)0:0; _vr; })
#define RECOMP_PSRLDQ(d, k) ({ V128 _rd=(d),_rt; for(int _i=0;_i<16;_i++) _rt.u8[_i]=(_i+(k)<16)?_rd.u8[_i+(k)]:0; _rt; })
#define RECOMP_PSLLDQ(d, k) ({ V128 _rd=(d),_rt; for(int _i=0;_i<16;_i++) _rt.u8[_i]=(_i>=(k))?_rd.u8[_i-(k)]:0; _rt; })
#endif

static inline V128     rdv128(uint32_t va) { V128 v; memcpy(&v, (const void *)ADDR(va), 16); return v; }
static inline void     wrv128(uint32_t va, V128 v) { memcpy((void *)ADDR(va), &v, 16); }
static inline uint64_t rdm64(uint32_t va) { uint64_t v; memcpy(&v, (const void *)ADDR(va), 8); return v; }
static inline void     wrm64(uint32_t va, uint64_t v) { memcpy((void *)ADDR(va), &v, 8); }
static inline uint32_t rdm32(uint32_t va) { uint32_t v; memcpy(&v, (const void *)ADDR(va), 4); return v; }
static inline void     wrm32(uint32_t va, uint32_t v) { memcpy((void *)ADDR(va), &v, 4); }
static inline float    rdmf32(uint32_t va) { float v; memcpy(&v, (const void *)ADDR(va), 4); return v; }
static inline double   rdmf64(uint32_t va) { double v; memcpy(&v, (const void *)ADDR(va), 8); return v; }

/* Saturation, the lane's own range. The sum or difference is computed a width
 * up, so the clamp can see the overflow. */
static inline int32_t simd_sat_i8 (int32_t v) { return v > 127 ? 127 : v < -128 ? -128 : v; }
static inline int32_t simd_sat_u8 (int32_t v) { return v > 255 ? 255 : v < 0 ? 0 : v; }
static inline int32_t simd_sat_i16(int32_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }
static inline int32_t simd_sat_u16(int32_t v) { return v > 65535 ? 65535 : v < 0 ? 0 : v; }

/* float -> int32. Out of range (and NaN) is the "integer indefinite" value
 * 0x80000000, where a C cast is undefined behaviour. */
static inline int32_t simd_cvtt_i32(double v) {
    return (v >= -2147483648.0 && v < 2147483648.0) ? (int32_t)v : (int32_t)0x80000000;
}
static inline int32_t simd_cvt_i32_mxcsr(double v, uint32_t mxcsr) {
    double r;
    switch ((mxcsr >> 13) & 3) {
    case 0:  r = nearbyint(v); break;
    case 1:  r = floor(v); break;
    case 2:  r = ceil(v); break;
    default: r = trunc(v); break;
    }
    return simd_cvtt_i32(r);
}
static inline int32_t simd_cvt_i32(double v) {
    return simd_cvt_i32_mxcsr(v, g_mxcsr);
}

/* (U)COMISS/SD: an EFLAGS image for the lifter's FK_EFLAGS state.
 * unordered ZF=PF=CF=1; less CF=1; equal ZF=1; OF/SF/AF cleared. */
static inline uint32_t simd_comi_eflags(double a, double b) {
    if (a != a || b != b) return 0x45u;
    if (a < b) return 0x01u;
    if (a == b) return 0x40u;
    return 0u;
}

#endif
