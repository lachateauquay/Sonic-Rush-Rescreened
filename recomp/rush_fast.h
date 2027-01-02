// Straight-line form of the translated ARM9 code. See recomp/fastbank.py.
#include "runtime_arm.h"
typedef union { uint32_t w; uint16_t h; uint8_t b; } RushCell;   // keeps guest memory apart from g_cpu
extern uint32_t g_crs[]; extern uint32_t g_crs_depth;
int rush_fast_service(uint32_t pc) __attribute__((cold));
uint32_t rush_slow_r32(uint32_t) __attribute__((cold)); uint32_t rush_slow_r16(uint32_t) __attribute__((cold)); uint32_t rush_slow_r8(uint32_t) __attribute__((cold));
void rush_slow_w32(uint32_t, uint32_t) __attribute__((cold)); void rush_slow_w16(uint32_t, uint32_t) __attribute__((cold)); void rush_slow_w8(uint32_t, uint32_t) __attribute__((cold));
uint32_t rush_slow_cycles(uint32_t, uint32_t, uint32_t) __attribute__((cold));
#define RUSH_COLD __attribute__((cold, noinline))
uint64_t rush_ldr(uint32_t) RUSH_COLD; uint64_t rush_ldrh(uint32_t) RUSH_COLD; uint64_t rush_ldrsh(uint32_t) RUSH_COLD;
uint32_t rush_str(uint32_t, uint32_t) RUSH_COLD; uint32_t rush_strh(uint32_t, uint32_t) RUSH_COLD;
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define MAIN_OFF(a) ((a) - 0x02000000u)
#define MAIN_SPAN 0x00400000u
#define DTCM_OFF(a) ((a) - 0x027E0000u)
#define DTCM_SPAN 0x4000u
#define MAINP(o) ((RushCell*)(g_busf_main.data + (o)))
#define DTCMP(o) ((RushCell*)(g_busf_dtcm.data + (o)))
#define TOUCH(win, o) do { uint32_t* g_ = &(win).gen[(o) >> 12]; *g_ = (*g_ + 2u) | 1u; } while (0)
#define FLUSH() do { g_runtime_cycles += cyc; cyc = 0u; } while (0)
#define COMMIT() do { g_cpu.cpsr = (g_cpu.cpsr & 0x0FFFFFFFu) | (fn << 31) | (fz << 30) | (fc << 29) | (fv << 28); } while (0)
#define LOADF() do { const uint32_t p_ = g_cpu.cpsr; fn = p_ >> 31; fz = (p_ >> 30) & 1u; fc = (p_ >> 29) & 1u; fv = (p_ >> 28) & 1u; fl = fn != fv; } while (0)
#define LOCALS uint32_t cyc = 0u, slow = 0u, fn, fz, fc, fv, fl
#define HEADAT(pc) do { if (UNLIKELY(g_runtime_cycles + cyc >= g_nds_fast_limit)) { FLUSH(); COMMIT(); if (rush_fast_service(pc)) return; LOADF(); } } while (0)
#define POLL(pc) do { if (UNLIKELY(slow)) { slow = 0u; HEADAT(pc); } } while (0)
#define SLOW() do { g_cpu.R[15] = PC_; FLUSH(); slow = 1u; } while (0)
#define TICK(n) (cyc += (n))

#define bus_read_u32(a) ({ const uint32_t a_ = (a); uint32_t v_; if (LIKELY(MAIN_OFF(a_) < MAIN_SPAN)) v_ = MAINP(MAIN_OFF(a_))->w; \
    else if (LIKELY(DTCM_OFF(a_) < DTCM_SPAN)) v_ = DTCMP(DTCM_OFF(a_))->w; else { SLOW(); v_ = rush_slow_r32(a_); } v_; })
#define bus_read_u16(a) ({ const uint32_t a_ = (a); uint32_t v_; if (LIKELY(MAIN_OFF(a_) < MAIN_SPAN)) v_ = MAINP(MAIN_OFF(a_))->h; \
    else if (LIKELY(DTCM_OFF(a_) < DTCM_SPAN)) v_ = DTCMP(DTCM_OFF(a_))->h; else { SLOW(); v_ = rush_slow_r16(a_); } (uint16_t)v_; })
#define bus_read_u8(a) ({ const uint32_t a_ = (a); uint32_t v_; if (LIKELY(MAIN_OFF(a_) < MAIN_SPAN)) v_ = MAINP(MAIN_OFF(a_))->b; \
    else if (LIKELY(DTCM_OFF(a_) < DTCM_SPAN)) v_ = DTCMP(DTCM_OFF(a_))->b; else { SLOW(); v_ = rush_slow_r8(a_); } (uint8_t)v_; })
#define WRITE_(a, v, f, s) do { const uint32_t a_ = (a), w_ = (v); if (LIKELY(MAIN_OFF(a_) < MAIN_SPAN)) { MAINP(MAIN_OFF(a_))->f = w_; TOUCH(g_busf_main, MAIN_OFF(a_)); } \
    else if (LIKELY(DTCM_OFF(a_) < DTCM_SPAN)) { DTCMP(DTCM_OFF(a_))->f = w_; TOUCH(g_busf_dtcm, DTCM_OFF(a_)); } else { SLOW(); s(a_, w_); } } while (0)
#define bus_write_u32(a, v) WRITE_(a, v, w, rush_slow_w32)
#define bus_write_u16(a, v) WRITE_(a, v, h, rush_slow_w16)
#define bus_write_u8(a, v) WRITE_(a, v, b, rush_slow_w8)
static inline uint32_t rush_mem_cycles(uint32_t a, uint32_t width, uint32_t seq) {
    if (LIKELY(MAIN_OFF(a) < MAIN_SPAN)) return seq ? 1u : 3u;
    if (LIKELY(DTCM_OFF(a) < DTCM_SPAN)) return 1u;
    return rush_slow_cycles(a, width, seq);
}
#define runtime_mem_cycles rush_mem_cycles
static inline uint32_t rush_refill(uint32_t t) {
    if (LIKELY(MAIN_OFF(t) < MAIN_SPAN)) {
        if (t & 1u) return (t & 2u) ? 3u + ((((t & ~1u) + 2u) & 0x1Fu) ? 1u : 3u) : 3u;
        return 3u + (((t + 4u) & 0x1Fu) ? 1u : 3u);
    }
    return arm9_refill_cycles(t);
}
#define arm9_refill_cycles rush_refill
#define runtime_mul_cycles(a, b, c) 1u
static inline void rush_push(uint32_t key) {
    if (UNLIKELY(g_crs_depth >= NDS_RUNTIME_CALL_STACK_CAPACITY)) { runtime_call_push_return(key); return; }
    g_crs[g_crs_depth++] = key;
}
static inline int rush_ret(uint32_t pc) {
    const uint32_t key = (pc & ~1u) | ((g_cpu.cpsr >> 5) & 1u), d = g_crs_depth;
    if (LIKELY(d && g_crs[d - 1u] == key)) { g_crs_depth = d - 1u; return 1; }
    return runtime_call_should_return(pc);
}
#define cpsr_c() fc
static inline int rush_cond(unsigned c, uint32_t fn, uint32_t fz, uint32_t fc, uint32_t fv, uint32_t fl) {
    switch (c) {
        case 0: return fz; case 1: return !fz; case 2: return fc; case 3: return !fc; case 4: return fn; case 5: return !fn;
        case 6: return fv; case 7: return !fv; case 8: return fc && !fz; case 9: return !fc || fz; case 10: return !fl; case 11: return fl;
        case 12: return !fz && !fl; case 13: return fz || fl; case 14: return 1; default: return 0;
    }
}
#define arm_cond_passes_i(c) rush_cond(c, fn, fz, fc, fv, fl)
#define arm_set_nz(r) do { const uint32_t r_ = (r); fn = r_ >> 31; fz = r_ == 0u; fl = fn ^ fv; } while (0)
#define arm_set_nzc_logic(r, c) do { const uint32_t c_ = !!(c); arm_set_nz(r); fc = c_; } while (0)
#define arm_set_nzcv_add(a, b, r) do { const uint32_t x_ = (a), y_ = (b), r_ = (r); fn = r_ >> 31; fz = r_ == 0u; fc = r_ < x_; fv = (~(x_ ^ y_) & (x_ ^ r_)) >> 31; fl = fn ^ fv; } while (0)
#define arm_set_nzcv_sub(a, b, r) do { const uint32_t x_ = (a), y_ = (b), r_ = (r); fn = r_ >> 31; fz = r_ == 0u; fc = x_ >= y_; fv = ((x_ ^ y_) & (x_ ^ r_)) >> 31; fl = (int32_t)x_ < (int32_t)y_; } while (0)
#define arm_set_nzcv_adc(a, b, c, r) do { const uint32_t x_ = (a), y_ = (b), r_ = (r); const uint64_t w_ = (uint64_t)x_ + y_ + (c); fn = r_ >> 31; fz = r_ == 0u; fc = (uint32_t)(w_ >> 32); fv = (~(x_ ^ y_) & (x_ ^ r_)) >> 31; fl = fn ^ fv; } while (0)
#define arm_set_nzcv_sbc(a, b, c, r) do { const uint32_t x_ = (a), y_ = (b), r_ = (r); const uint64_t w_ = (uint64_t)x_ + (uint32_t)~y_ + (c); fn = r_ >> 31; fz = r_ == 0u; fc = (uint32_t)(w_ >> 32); fv = ((x_ ^ y_) & (x_ ^ r_)) >> 31; fl = fn ^ fv; } while (0)
// One aligned access: bounds, alignment and data timing share a single test.
#define NEAR_(o, span, al) (((o) & ~((span) - 1u) | (o) & (al)) == 0u)
#define LDR(v, ea, d) do { const uint32_t e_ = (ea); if (LIKELY(NEAR_(MAIN_OFF(e_), MAIN_SPAN, 3u))) { v = MAINP(MAIN_OFF(e_))->w; d += 3u; } \
    else if (LIKELY(NEAR_(DTCM_OFF(e_), DTCM_SPAN, 3u))) { v = DTCMP(DTCM_OFF(e_))->w; d += 1u; } \
    else { SLOW(); const uint64_t q_ = rush_ldr(e_); v = (uint32_t)q_; d += (uint32_t)(q_ >> 32); } } while (0)
#define LDRH(v, ea, d) do { const uint32_t e_ = (ea); if (LIKELY(NEAR_(MAIN_OFF(e_), MAIN_SPAN, 1u))) { v = MAINP(MAIN_OFF(e_))->h; d += 3u; } \
    else if (LIKELY(NEAR_(DTCM_OFF(e_), DTCM_SPAN, 1u))) { v = DTCMP(DTCM_OFF(e_))->h; d += 1u; } \
    else { SLOW(); const uint64_t q_ = rush_ldrh(e_); v = (uint32_t)q_; d += (uint32_t)(q_ >> 32); } } while (0)
#define LDRSH(v, ea, d) do { const uint32_t e_ = (ea); if (LIKELY(NEAR_(MAIN_OFF(e_), MAIN_SPAN, 1u))) { v = (uint32_t)(int32_t)(int16_t)MAINP(MAIN_OFF(e_))->h; d += 3u; } \
    else if (LIKELY(NEAR_(DTCM_OFF(e_), DTCM_SPAN, 1u))) { v = (uint32_t)(int32_t)(int16_t)DTCMP(DTCM_OFF(e_))->h; d += 1u; } \
    else { SLOW(); const uint64_t q_ = rush_ldrsh(e_); v = (uint32_t)q_; d += (uint32_t)(q_ >> 32); } } while (0)
#define STORE_(ea, x, d, f, al, width, slowop) do { const uint32_t e_ = (ea), s_ = (x); if (LIKELY(NEAR_(MAIN_OFF(e_), MAIN_SPAN, al))) { MAINP(MAIN_OFF(e_))->f = s_; TOUCH(g_busf_main, MAIN_OFF(e_)); d += 3u; } \
    else if (LIKELY(NEAR_(DTCM_OFF(e_), DTCM_SPAN, al))) { DTCMP(DTCM_OFF(e_))->f = s_; TOUCH(g_busf_dtcm, DTCM_OFF(e_)); d += 1u; } \
    else { SLOW(); d += slowop(e_, s_); } } while (0)
#define STR(ea, x, d) STORE_(ea, x, d, w, 3u, 4u, rush_str)
#define STRH(ea, x, d) STORE_(ea, x, d, h, 1u, 2u, rush_strh)
