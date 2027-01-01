/* RYPE runtime, Apache-2.0. Z# omits the standalone compiler and CLI. */
/* RYPE for Windows x64 -- single-file C17 bootstrap and runtime
 *
 * Compile this file normally to seed the compiler from src/. Other modes
 * are selected by the build itself: RYPE_RUNTIME_IMPL precompiles the
 * application runtime, RYPE_EMBEDDED provides the generated C prelude.
 *
 * The C snapshot at the end is generated from the compiler's RYPE sources.
 * Regenerate only that marked block when the seed language needs updating.
 */
#if !defined(RYPE_EMBEDDED) && !defined(RYPE_RUNTIME_IMPL)
#define RYPE_BOOTSTRAP
#define RYPE_COMPILER
#endif

/* ---- Shared values and inline operations ---- */
// RYPE's C ABI. Values are two words on x64. Strings are immutable UTF-8
// views. A substring keeps the original storage and never copies its bytes.
#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <string.h>
#include <limits.h>
#include <float.h>
#include <math.h>

// Shared libraries isolate invocation state across host threads. Applications
// and the compiler do not pay for thread-local access.
#if defined(RYPE_LIBRARY) && defined(_MSC_VER)
#define R_TLS __declspec(thread)
#elif defined(RYPE_LIBRARY)
#define R_TLS _Thread_local
#else
#define R_TLS
#endif

#if defined(_MSC_VER)
#define R_INLINE static __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define R_INLINE static inline __attribute__((always_inline))
#else
#define R_INLINE static inline
#endif

// Small Result helpers benefit from keeping construction next to match.
// GCC and Clang must be free to decline inlining recursive RYPE functions.
#if defined(_MSC_VER) && !defined(__clang__)
#define R_RESULT_FN static __forceinline
#else
#define R_RESULT_FN static inline
#endif

typedef struct RTable RTable;
typedef struct {
    union { int64_t n; uint64_t w; double d; const char *s; RTable *table; void *ptr; };
    int64_t tag;  // length + 1 for strings. Static zero initialization is NILE.
} V;
enum { R_NIL = 0, R_NUM = -1, R_TABLE = -2, R_VOID = -3, R_UINT = -4,
       R_F32 = -5, R_F64 = -6, R_BOOL = -7, R_ARRAY = -8, R_STRUCT = -9, R_REF = -10,
       R_BORROW = -11 };
// Inline variants use otherwise unused negative tags. The data word is
// unchanged, including all 64 bits of a signed, unsigned or float payload.
// One layer packs [payload tag | 16-bit type ID | 13-bit arm]. IDs start
// at 1, leaving the existing scalar tags and string lengths disjoint.
enum { R_ARM_BITS = 13, R_LAYER_BITS = 29, R_ARM_LIMIT = 1 << R_ARM_BITS };
R_INLINE int r_inline_variant(V v) { return v.tag <= -R_ARM_LIMIT; }
R_INLINE uint64_t r_variant_code(V v) { return 0 - (uint64_t)v.tag; }
R_INLINE size_t r_variant_type(V v) {
    return (size_t)((r_variant_code(v) >> R_ARM_BITS) & UINT16_MAX);
}
static V r_nil(void) { V v = {0}; return v; }
static V r_void(void) { V v = {0}; v.tag = R_VOID; return v; }
static V r_i(int64_t n) { V v; v.n = n; v.tag = R_NUM; return v; }
static V r_u(uint64_t n) { V v; v.w = n; v.tag = R_UINT; return v; }
static V r_boolean(int b) { V v; v.n = !!b; v.tag = R_BOOL; return v; }
static V r_pointer(void *p) { V v; v.ptr = p; v.tag = R_REF; return v; }
static V r_ptr(V v) { return v.tag == R_REF ? v : r_nil(); }
static V r_float(double n) {
    if (!isfinite(n)) return r_nil();
    V v; v.d = n; v.tag = R_F64; return v;
}
static V r_float32(double n) {
    if (!(n >= -FLT_MAX && n <= FLT_MAX)) return r_nil();
    V v; v.d = (float)n; v.tag = R_F32; return v;
}
static int r_integral(V v) { return v.tag == R_NUM || v.tag == R_UINT; }
static int r_floating(V v) { return v.tag == R_F32 || v.tag == R_F64; }
static uint64_t r_bits(V v) { return v.tag == R_UINT ? v.w : (uint64_t)v.n; }
static V r_view(const char *s, size_t n) { V v; v.s = s; v.tag = (int64_t)n + 1; return v; }
#define r_lit(s) r_view((s), sizeof(s) - 1)
static V r_s(const char *s) { return r_view(s, strlen(s)); }
static size_t r_len(V v) { return (size_t)(v.tag - 1); }
static int r_truth(V v) {
    if (v.tag == R_NUM || v.tag == R_BOOL) return v.n != 0;
    if (v.tag == R_UINT) return v.w != 0;
    if (r_floating(v)) return v.d != 0;
    return v.tag == R_TABLE || v.tag == R_ARRAY || v.tag == R_BORROW || v.tag == R_STRUCT ||
           (v.tag == R_REF && v.ptr) || v.tag > 1 || r_inline_variant(v);
}
static V r_not(V v) { return r_i(!r_truth(v)); }
static V r_isnil(V v) { return r_i(v.tag == R_NIL); }
static V r_isstring(V v) { return r_i(v.tag > 0); }
static V r_string(V v) { return v.tag > 0 ? v : r_nil(); }
static V r_str32(V v) { return v.tag > 0 && r_len(v) <= UINT32_MAX ? v : r_nil(); }
static V r_any(V v) { return v; }

void r_panic(const char *message);
static R_TLS unsigned r_depth;
static void r_enter(void) {
    if (++r_depth > 512) r_panic("call depth exceeded");
}
static V r_leave(V v) { --r_depth; return v; }

V r_parse_int(V v);
V r_u64(V v);
V r_f32(V v);
V r_f64(V v);
V r_bool(V v);
V r_mixed_math(V a, V b, char op);
int r_mixed_compare(V a, V b);
// Keep the tag check visible to callers with an already typed integer.
// The general conversion can stay out of line on the uncommon path.
R_INLINE V r_int(V v) { return v.tag == R_NUM || v.tag == R_NIL ? v : r_parse_int(v); }
R_INLINE V r_i64(V v) { return r_int(v); }
#define R_NARROW(name, low, high) static V r_##name(V v) { \
    V n = r_int(v); \
    return n.tag == R_NUM && n.n >= (low) && n.n <= (high) ? n : r_nil(); }
R_NARROW(i8, INT8_MIN, INT8_MAX)
R_NARROW(i16, INT16_MIN, INT16_MAX)
R_NARROW(i32, INT32_MIN, INT32_MAX)
R_NARROW(u8, 0, UINT8_MAX)
R_NARROW(u16, 0, UINT16_MAX)
R_NARROW(u32, 0, UINT32_MAX)
#undef R_NARROW
static V r_uint32(V v) { return r_u32(v); }
#define R_TEST(name) static V r_is##name(V v) { return r_i(r_##name(v).tag != R_NIL); }
R_TEST(int) R_TEST(i8) R_TEST(i16) R_TEST(i32) R_TEST(i64)
R_TEST(u8) R_TEST(u16) R_TEST(u32) R_TEST(u64) R_TEST(uint32)
R_TEST(f32) R_TEST(f64) R_TEST(bool) R_TEST(str32)
#undef R_TEST

R_INLINE V r_eq(V a, V b) {
    if (a.tag != b.tag)
        return r_i(a.tag < 0 && b.tag < 0 && r_mixed_compare(a, b) == 0);
    if (a.tag > 0) return r_i(a.s == b.s || memcmp(a.s, b.s, r_len(a)) == 0);
    if (a.tag == R_TABLE) return r_i(a.table == b.table);
    if (a.tag == R_STRUCT || a.tag == R_REF || a.tag == R_BORROW) return r_i(a.ptr == b.ptr);
    if (a.tag == R_UINT || a.tag == R_ARRAY) return r_i(a.w == b.w);
    if (r_floating(a)) return r_i(a.d == b.d);
    return r_i(a.tag == R_NIL || a.tag == R_VOID || a.n == b.n);
}
static V r_ne(V a, V b) { return r_not(r_eq(a, b)); }
#define R_CMP(name, op) \
static V r_si_##name(V a, V b) { return r_i(a.tag == R_NUM && b.tag == R_NUM && a.n op b.n); } \
static V r_##name(V a, V b) { \
    if (a.tag == R_NUM && b.tag == R_NUM) return r_i(a.n op b.n); \
    if (!a.tag || !b.tag) return r_i(0); \
    int cmp = r_mixed_compare(a, b); return r_i(cmp != 2 && cmp op 0); }
R_CMP(lt, <)
R_CMP(gt, >)
R_CMP(le, <=)
R_CMP(ge, >=)
#undef R_CMP
static V r_neg(V x) {
    if (x.tag == R_NUM && x.n != INT64_MIN) return r_i(-x.n);
    if (r_floating(x)) { x.d = -x.d; return x; }
    return x.tag == R_UINT && !x.w ? x : r_nil();
}
// A statically integral expression can only produce a signed word or NILE.
// Keep the full numeric dispatcher out of those loops.
static int r_si_truth(V v) { return v.tag == R_NUM && v.n != 0; }
static V r_si_eq(V a, V b) {
    return r_i(a.tag == b.tag && (a.tag == R_NIL || a.n == b.n));
}
static V r_si_ne(V a, V b) { return r_i(!r_si_eq(a, b).n); }
static V r_si_add(V a, V b) {
    if (a.tag != R_NUM || b.tag != R_NUM) return r_nil();
#if defined(__GNUC__) || defined(__clang__)
    int64_t c;
    return __builtin_add_overflow(a.n, b.n, &c) ? r_nil() : r_i(c);
#else
    int64_t c = (int64_t)((uint64_t)a.n + (uint64_t)b.n);
    V result = r_i(c);
    if (((a.n ^ c) & (b.n ^ c)) < 0) result.tag = R_NIL;
    return result;
#endif
}
static V r_si_sub(V a, V b) {
    if (a.tag != R_NUM || b.tag != R_NUM) return r_nil();
#if defined(__GNUC__) || defined(__clang__)
    int64_t c;
    return __builtin_sub_overflow(a.n, b.n, &c) ? r_nil() : r_i(c);
#else
    int64_t c = (int64_t)((uint64_t)a.n - (uint64_t)b.n);
    V result = r_i(c);
    if (((a.n ^ b.n) & (a.n ^ c)) < 0) result.tag = R_NIL;
    return result;
#endif
}
#if defined(_MSC_VER) && defined(_M_X64)
__int64 _mul128(__int64, __int64, __int64 *);
unsigned __int64 __umulh(unsigned __int64, unsigned __int64);
#pragma intrinsic(_mul128)
#pragma intrinsic(__umulh)
#endif
static V r_si_mul(V a, V b) {
    if (a.tag != R_NUM || b.tag != R_NUM) return r_nil();
#if defined(_MSC_VER) && defined(_M_X64)
    int64_t high, low = _mul128(a.n, b.n, &high);
    V result = r_i(low);
    if (high != (low >> 63)) result.tag = R_NIL;
    return result;
#elif defined(__GNUC__) || defined(__clang__)
    int64_t product;
    return __builtin_mul_overflow(a.n, b.n, &product) ? r_nil() : r_i(product);
#else
    if (a.n == 0 || b.n == 0) return r_i(0);
    if (a.n == -1) return r_neg(b);
    if (b.n == -1) return r_neg(a);
    if (a.n > 0 ? b.n > INT64_MAX / a.n || b.n < INT64_MIN / a.n
                : b.n < INT64_MAX / a.n || b.n > INT64_MIN / a.n) return r_nil();
    return r_i(a.n * b.n);
#endif
}
static int r_div_ok(V a, V b) {
    return a.tag == R_NUM && b.tag == R_NUM && b.n && !(a.n == INT64_MIN && b.n == -1);
}
static V r_si_div(V a, V b) { return r_div_ok(a,b) ? r_i(a.n / b.n) : r_nil(); }
static V r_si_mod(V a, V b) { return r_div_ok(a,b) ? r_i(a.n % b.n) : r_nil(); }

// Used only for a literal divisor, so MSVC computes the reciprocal at build
// time. For 0 <= n < 2^32 and 0 < d < 2^32, let m = ceil(2^64 / d).
// Then n*(m*d - 2^64) < 2^64. The high word of (n*m mod 2^64)*d
// is therefore exactly n mod d, including d == 1 (m wraps to zero).
static V r_si_mod_const(V a, V b) {
#if defined(_MSC_VER) && defined(_M_X64)
    if (!r_div_ok(a, b)) return r_nil();
    if ((uint64_t)a.n <= UINT32_MAX && (uint64_t)b.n <= UINT32_MAX) {
        uint64_t scale = UINT64_MAX / (uint64_t)b.n + 1;
        return r_i(__umulh(scale * (uint64_t)a.n, (uint64_t)b.n));
    }
    return r_i(a.n % b.n);
#else
    return r_si_mod(a, b);
#endif
}
#define R_NUMERIC(name, op) static V r_##name(V a, V b) { \
    if (a.tag == R_NUM && b.tag == R_NUM) return r_si_##name(a, b); \
    return !a.tag || !b.tag ? r_nil() : r_mixed_math(a, b, op); }
R_NUMERIC(add, '+')
R_NUMERIC(sub, '-')
R_NUMERIC(mul, '*')
R_NUMERIC(div, '/')
R_NUMERIC(mod, '%')
R_NUMERIC(mod_const, '%')
#undef R_NUMERIC

// A signed result interprets the low 64 bits as two's complement. All shifts
// operate on unsigned words so negative operands and count 63 are defined.
static V r_word(uint64_t bits, int unsign) {
    if (unsign) return r_u(bits);
    return r_i(bits <= INT64_MAX ? (int64_t)bits : -1 - (int64_t)~bits);
}
#define R_BITWISE(name, op) static V r_##name(V a, V b) { \
    if (!r_integral(a) || !r_integral(b)) return r_nil(); \
    return r_word(r_bits(a) op r_bits(b), a.tag == R_UINT || b.tag == R_UINT); }
R_BITWISE(band, &)
R_BITWISE(bor, |)
R_BITWISE(bxor, ^)
#undef R_BITWISE
static V r_bnot(V a) { return r_integral(a) ? r_word(~r_bits(a), a.tag == R_UINT) : r_nil(); }
static V r_shl(V a, V b) {
    if (!r_integral(a) || !r_integral(b) || r_bits(b) >= 64) return r_nil();
    return r_word(r_bits(a) << r_bits(b), a.tag == R_UINT);
}
static V r_shr(V a, V b) {
    if (!r_integral(a) || !r_integral(b) || r_bits(b) >= 64) return r_nil();
    uint64_t bits = r_bits(a), shift = r_bits(b);
    return r_word(a.tag == R_NUM && a.n < 0 ? ~(~bits >> shift) : bits >> shift, a.tag == R_UINT);
}

// One list keeps array widths, loads and checked stores consistent.
// Strings, dynamic values and records use tagged slots. A tag above RA_any
// carries the record ID, so even an untyped alias preserves element checks.
#define R_ARRAY_SCALARS(X) \
    X(int,  int64_t,  r_i,       n) \
    X(i8,   int8_t,   r_i,       n) \
    X(i16,  int16_t,  r_i,       n) \
    X(i32,  int32_t,  r_i,       n) \
    X(i64,  int64_t,  r_i,       n) \
    X(u8,   uint8_t,  r_i,       n) \
    X(u16,  uint16_t, r_i,       n) \
    X(u32,  uint32_t, r_i,       n) \
    X(u64,  uint64_t, r_u,       w) \
    X(f32,  float,    r_float32, d) \
    X(f64,  double,   r_float,   d) \
    X(bool, uint8_t,  r_boolean, n)
#define R_ARRAY_TAG(name, type, load, field) RA_##name,
enum { R_ARRAY_SCALARS(R_ARRAY_TAG) RA_string, RA_any };
#undef R_ARRAY_TAG

// The invocation owns all values unless a temporary scope is active. Writes
// across scope boundaries retain only values reachable from the destination.
// These frames must survive a longjmp out of a library call. Keep common
// depths in static per-thread storage, even on the first call from a host.
typedef struct RScope {
    struct RScope *parent;
    struct RBlock *blocks;
    struct RObject *objects;
    uint32_t arrays;
    unsigned depth;
} RScope;
enum { R_SCOPE_FRAMES = 8 };
extern R_TLS RScope *r_scope;
extern R_TLS RScope r_scope_frames[R_SCOPE_FRAMES];
void r_scope_overflow(void);
void r_scope_drain(RScope *frame);
V r_scope_unwind(V result, unsigned count);
V r_scope_keep_n(V value, unsigned count);
V r_promote(V value, RScope *owner);
R_INLINE V r_scope_store(V value, RScope *owner) {
    if (r_scope && owner != r_scope &&
        (value.tag > 0 || value.tag == R_STRUCT || value.tag == R_ARRAY || value.tag == R_TABLE))
        return r_promote(value, owner);
    return value;
}
R_INLINE V r_scope_keep(V value) { return r_scope_store(value, NULL); }
R_INLINE void r_scope_begin(void) {
    unsigned index = r_scope ? r_scope->depth : 0;
    if (index >= R_SCOPE_FRAMES) { r_scope_overflow(); return; }
    RScope *frame = &r_scope_frames[index];
    frame->parent = r_scope;
    frame->depth = index + 1;
    frame->arrays = UINT32_MAX;
    r_scope = frame;
}
R_INLINE void r_scope_end(void) {
    RScope *frame = r_scope;
    if (frame->blocks || frame->objects || frame->arrays != UINT32_MAX ||
        frame->depth > R_SCOPE_FRAMES) r_scope_drain(frame);
    else r_scope = frame->parent;
}
R_INLINE V r_scope_return(V result, unsigned count) {
    if (count != 1) return r_scope_unwind(result, count);
    V value = r_scope_store(result, r_scope->parent);
    r_scope_end();
    return value;
}

typedef struct RArray {
    void *data;
    union { size_t count; uint32_t next; };
    uint32_t generation;
    RScope *scope;
    uint32_t prevScoped, nextScoped;
    int type;
    unsigned char width, dynamic;
} RArray;

// The low word selects a slot. The high word distinguishes its successive
// occupants. Only the page table moves on growth, never a live descriptor.
enum { R_ARRAY_PAGE = 32 };
extern R_TLS RArray **r_arrays;
extern R_TLS uint32_t r_array_used;
static inline RArray *r_array_slot(uint32_t index) {
    return &r_arrays[index / R_ARRAY_PAGE][index % R_ARRAY_PAGE];
}
static inline RArray *r_live_array(V value) {
    if (value.tag == R_BORROW) return value.ptr;
    if (value.tag != R_ARRAY || (uint32_t)value.w >= r_array_used) return NULL;
    RArray *a = r_array_slot((uint32_t)value.w);
    return a->generation == (uint32_t)(value.w >> 32) && a->data ? a : NULL;
}
static inline size_t r_offset(V index) {
    uint64_t i = index.tag == R_NUM ? (uint64_t)index.n :
                 index.tag == R_UINT ? index.w : UINT64_MAX;
    return i <= INT64_MAX && i < SIZE_MAX ? (size_t)i : SIZE_MAX;
}
static inline V r_array_check(V value, int type, size_t count) {
    RArray *a = r_live_array(value);
    return a && a->type == type && (count == SIZE_MAX || count == a->count) ? value : r_nil();
}
R_INLINE V r_buffer(V v) {
    return v.tag == R_BORROW ? v : r_array_check(v, RA_u8, SIZE_MAX);
}
// Stack descriptors are never entered into the owning slot table. Empty views
// use a non-null base even when a caller passes (NULL, 0).
static V r_borrow(RArray *a, uint8_t *data, size_t count) {
    a->data = data ? (void *)data : (void *)a;
    a->count = count;
    a->scope = NULL;
    a->type = RA_u8;
    a->width = 1;
    a->dynamic = 0;
    V v; v.tag = R_BORROW; v.ptr = a; return v;
}
static V r_array_index(V array, V index) {
    RArray *a = r_live_array(array);
    size_t i = r_offset(index);
    if (!a || i >= a->count) return r_nil();
    switch (a->type) {
#define R_LOAD(name, type, load, field) case RA_##name: return load(((type *)a->data)[i]);
        R_ARRAY_SCALARS(R_LOAD)
#undef R_LOAD
        default: return ((V *)a->data)[i];
    }
}
// Only native byte views carry R_BORROW. Their lengths are below INT64_MAX,
// so a single unsigned bounds test also rejects negative signed indices.
// Keep the owning array's generation check and type switch out of this path.
R_INLINE V r_index(V array, V index) {
    if (array.tag != R_BORROW || index.tag != R_NUM) return r_array_index(array, index);
    const RArray *a = array.ptr;
    uint64_t i = (uint64_t)index.n;
    return i < a->count ? r_i(((const uint8_t *)a->data)[i]) : r_nil();
}
V r_record_copy(V src, size_t type);
static inline int r_store(RArray *a, size_t i, V *value) {
    switch (a->type) {
#define R_STORE(name, type, load, field) case RA_##name: \
        *value = r_##name(*value); \
        if (value->tag == R_NIL) return 0; \
        ((type *)a->data)[i] = (type)value->field; \
        return 1;
        R_ARRAY_SCALARS(R_STORE)
#undef R_STORE
        default:
            if (value->tag == R_VOID || (a->type == RA_string && value->tag <= 0)) return 0;
            if (a->type > RA_any) {
                *value = r_record_copy(*value, a->type - RA_any);
                if (value->tag == R_NIL) return 0;
            }
            *value = r_scope_store(*value, a->scope);
            ((V *)a->data)[i] = *value;
            return 1;
    }
}
static inline V r_set(V array, V index, V value) {
    RArray *a = r_live_array(array);
    size_t i = r_offset(index);
    return a && i < a->count && r_store(a, i, &value) ? value : r_nil();
}
V r_array(int type, size_t count);
V r_array_init(int type, size_t count, ...);
V bi_alloc(V length);
V bi_free(V buffer);
V bi_resize(V buffer, V length);
V bi_readBytes(V path);
V bi_writeBytes(V path, V buffer);
V bi_copy(V dest, V destIndex, V src, V srcIndex, V count);
V bi_fill(V buffer, V value);
static inline V bi_sizeof(V s) {
    if (s.tag > 0) return r_i(s.tag - 1);
    RArray *a = r_live_array(s);
    return a ? r_i((int64_t)(a->count * a->width)) : r_nil();
}
R_INLINE V bi_len(V s) {
    if (s.tag == R_BORROW) return r_i((int64_t)((const RArray *)s.ptr)->count);
    if (s.tag > 0) return r_i(s.tag - 1);
    RArray *a = r_live_array(s);
    return a ? r_i((int64_t)a->count) : r_nil();
}
R_INLINE V bi_byte(V s, V at) {
    size_t i = r_offset(at);
    if (s.tag > 0) return i < r_len(s) ? r_i((unsigned char)s.s[i]) : r_nil();
    RArray *a = r_live_array(s);
    if (!a || a->type >= RA_string || i >= a->count * a->width) return r_nil();
    return r_i(((const unsigned char *)a->data)[i]);
}

#if defined(__SSE2__) || (defined(_M_X64) && !defined(_M_ARM64EC))
#include <emmintrin.h>
#if defined(__SSSE3__) || defined(__AVX2__)
#include <tmmintrin.h>
#endif
// SSE2 is part of the x86-64 baseline. Read exactly one unaligned block.
R_INLINE int r_digits16(const char *p, uint64_t *out) {
    __m128i bytes = _mm_loadu_si128((const __m128i *)p);
    __m128i digits = _mm_sub_epi8(bytes, _mm_set1_epi8('0'));
    // Saturating addition sets the top bit of every lane outside 0..9.
    if (_mm_movemask_epi8(_mm_adds_epu8(digits, _mm_set1_epi8(118)))) return 0;
#if defined(__SSSE3__) || defined(__AVX2__)
    // Multiply adjacent digits by 10 and 1 and sum each pair.
    __m128i pairs = _mm_maddubs_epi16(digits, _mm_set1_epi16((1 << 8) | 10));
#else
    __m128i tens = _mm_and_si128(digits, _mm_set1_epi16(255));
    __m128i pairs = _mm_add_epi16(_mm_mullo_epi16(tens, _mm_set1_epi16(10)), _mm_srli_epi16(digits, 8));
#endif
    __m128i quads = _mm_madd_epi16(pairs, _mm_set1_epi32((1 << 16) | 100));
    __m128i halves = _mm_madd_epi16(_mm_packs_epi32(quads, quads), _mm_set1_epi32((1 << 16) | 10000));
    *out = (uint32_t)_mm_cvtsi128_si32(halves) * UINT64_C(100000000)
         + (uint32_t)_mm_cvtsi128_si32(_mm_srli_si128(halves, 4));
    return 1;
}
#endif

// Specialize constant field widths at the call site. At most 18 decimal
// digits always fit under either signed or unsigned 64-bit parsing limits.
R_INLINE int r_digits(const char *p, size_t count, uint64_t limit, uint64_t *out) {
#if defined(__SSE2__) || (defined(_M_X64) && !defined(_M_ARM64EC))
    if (count == 16) return r_digits16(p, out);
#endif
    const int check = count > 18;
    uint64_t n = 0;
#if defined(_WIN32) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    // Validate the whole field in one test, then combine adjacent digits.
    // (v * 2561) >> 8 gives 10 * low + high in each selected byte.
    if (count == 2) {
        uint16_t bytes;
        memcpy(&bytes, p, sizeof bytes);
        uint32_t v = (uint32_t)bytes - 0x3030u;
        if ((v | (bytes + 0x4646u)) & 0x8080u) return 0;
        *out = ((v * 2561u) >> 8) & 255u;
        return 1;
    }
    if (count == 4) {
        uint32_t bytes;
        memcpy(&bytes, p, sizeof bytes);
        uint32_t v = bytes - 0x30303030u;
        if ((v | (bytes + 0x46464646u)) & 0x80808080u) return 0;
        uint32_t pairs = ((v * 2561u) >> 8) & 0x00ff00ffu;
        *out = (pairs & 255u) * 100 + (pairs >> 16);
        return 1;
    }
    while (count >= 8) {
        uint64_t bytes;
        memcpy(&bytes, p, sizeof bytes);
        // The first byte outside '0'..'9' sets a high bit in at least one
        // word. Valid lower bytes never carry or borrow across a lane.
        uint64_t v = bytes - UINT64_C(0x3030303030303030);
        if ((v | (bytes + UINT64_C(0x4646464646464646))) & UINT64_C(0x8080808080808080)) return 0;
        // Combine adjacent digits into pairs, then groups of four and eight.
        v = (v * 10 + (v >> 8)) & UINT64_C(0x00ff00ff00ff00ff);
        v = (v * 100 + (v >> 16)) & UINT64_C(0x0000ffff0000ffff);
        uint32_t block = (uint32_t)v * 10000 + (uint32_t)(v >> 32);
        if (check && n > (limit - block) / 100000000) return 0;
        n = n * 100000000 + block;
        p += 8;
        count -= 8;
    }
#endif
    while (count) {
        unsigned digit = (unsigned)(*p++ - '0');
        if (digit > 9 || (check && n > (limit - digit) / 10)) return 0;
        n = n * 10 + digit;
        --count;
    }
    *out = n;
    return 1;
}
R_INLINE V bi_parseDigits(V s, V start, V width) {
    size_t first = r_offset(start), count = r_offset(width);
    if (s.tag <= 0 || !count || first > r_len(s) || count > r_len(s) - first) return r_nil();
    uint64_t n;
    return r_digits(s.s + first, count, INT64_MAX, &n) ? r_i((int64_t)n) : r_nil();
}
static V bi_slice(V s, V start, V end) {
    size_t first = r_offset(start), last = r_offset(end);
    if (s.tag <= 0 || first > last || last > r_len(s)) return r_nil();
    return r_view(s.s + first, last - first);
}
// char1 refers to one UTF-8 code point, even when it occupies multiple bytes.
static size_t r_width(V s) {
    unsigned char first = (unsigned char)s.s[0];
    size_t n = first < 192 ? 1 : first < 224 ? 2 : first < 240 ? 3 : 4;
    if (n > r_len(s)) return 1;
    for (size_t i = 1; i < n; ++i)
        if ((s.s[i] & 192) != 128) return 1;
    return n;
}
static V r_first(V s) {
    return s.tag <= 1 ? r_nil() : r_view(s.s, r_width(s));
}
static V r_rest(V s) {
    if (s.tag <= 1) return s.tag == 1 ? s : r_nil();
    size_t width = r_width(s);
    return r_view(s.s + width, r_len(s) - width);
}

static V bi_int(V v) { return r_int(v); }
// Records follow the allocation scope of their longest-lived binding.
// The compiler resolves names to fixed offsets and assigns each shape an ID.
typedef struct {
    RScope *scope;
    uint32_t type, count;
    const char *nested;
    V fields[];
} RRecord;
V r_record(size_t type, size_t count);
V r_record_shape(size_t type, size_t count, const char *nested);
// A variant's private tag and payload cannot be assigned through a field.
// Copy mutable struct payloads when they are bound, not on every handoff.
R_INLINE V r_variant_check(V v, size_t type) {
    if (r_inline_variant(v)) return r_variant_type(v) == type ? v : r_nil();
    return v.tag == R_STRUCT && ((RRecord *)v.ptr)->type == type ? v : r_nil();
}
static V r_field(V v, size_t index) {
    RRecord *record = v.tag == R_STRUCT ? v.ptr : NULL;
    return record && index < record->count ? record->fields[index] : r_nil();
}
static void r_setfield(V v, size_t index, V value) {
    RRecord *record = v.tag == R_STRUCT ? v.ptr : NULL;
    if (record && index < record->count)
        record->fields[index] = r_scope_store(value, record->scope);
}
static V r_box_variant(size_t type, size_t arm, V payload) {
    V boxed = r_record(type, 2);
    r_setfield(boxed, 0, r_i((int64_t)arm));
    r_setfield(boxed, 1, payload);
    return boxed;
}
R_INLINE V r_pack_variant(size_t type, size_t arm, V payload) {
    // Only pack values without references. A deeper chain, oversized ID
    // or storage needing scope promotion uses the existing record path.
    uint64_t inner = r_variant_code(payload);
    if (type <= UINT16_MAX && arm < R_ARM_LIMIT && inner <= (INT64_MAX >> R_LAYER_BITS) &&
        (r_inline_variant(payload) || payload.tag == R_NIL || r_integral(payload) ||
         r_floating(payload) || payload.tag == R_BOOL)) {
        payload.tag = -(int64_t)((inner << R_LAYER_BITS) | ((uint64_t)type << R_ARM_BITS) | arm);
        return payload;
    }
    return r_box_variant(type, arm, payload);
}
R_INLINE V r_variant_tag(V v) {
    if (r_inline_variant(v)) return r_i(r_variant_code(v) & (R_ARM_LIMIT - 1));
    return r_field(v, 0);
}
R_INLINE V r_variant_payload(V v) {
    if (!r_inline_variant(v)) return r_field(v, 1);
    v.tag = -(int64_t)(r_variant_code(v) >> R_LAYER_BITS);
    return v;
}
V bi_table(void);
V bi_lookup(V map, V key);
V bi_put(V map, V key, V value);
V bi_cat(int count, ...);
V bi_str(V v);
V bi_arg(V i);
V bi_print(V v);

// A resolved address is kept for the lifetime of the generated module.
// The slot lives outside the invocation arena and can be shared by threads.
#ifdef _WIN32
typedef struct { void *volatile address; } RImport;
void *r_import(RImport *slot, const char *library, const char *symbol);
#else
#include <stdatomic.h>
typedef struct { _Atomic(void *) address; } RImport;
#endif


#if !defined(RYPE_PROGRAM)
/* ---- Native runtime ---- */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <errno.h>

#ifdef RYPE_LIBRARY
#include <setjmp.h>
static R_TLS jmp_buf r_trap;
static R_TLS const char *r_fault;
void r_panic(const char *message) {
    r_fault = message;
    longjmp(r_trap, 1);
}
#else
void r_panic(const char *message) {
    fprintf(stderr, "RYPE: %s\n", message);
    exit(1);
}
#endif

// Compare integer and floating values without rounding a 64-bit integer to
// double. First compare with the truncated value, then any fractional part.
static int r_integer_cmp_float(V a, double d) {
    if (a.tag == R_UINT) {
        if (d < 0) return 1;
        if (d >= 18446744073709551616.0) return -1;
        uint64_t u = (uint64_t)d;
        if (a.w != u) return a.w < u ? -1 : 1;
    } else {
        if (d < -9223372036854775808.0) return 1;
        if (d >= 9223372036854775808.0) return -1;
        int64_t i = (int64_t)d;
        if (a.n != i) return a.n < i ? -1 : 1;
    }
    double rounded = a.tag == R_UINT ? (double)a.w : (double)a.n;
    return (rounded > d) - (rounded < d);
}

// -1, 0 and 1 indicate ordering. The sentinel 2 means incomparable.
int r_mixed_compare(V a, V b) {
    if (a.tag == R_BOOL) a.tag = R_NUM;
    if (b.tag == R_BOOL) b.tag = R_NUM;
    if ((!r_integral(a) && !r_floating(a)) || (!r_integral(b) && !r_floating(b))) return 2;
    if (r_floating(a)) {
        if (r_floating(b)) return (a.d > b.d) - (a.d < b.d);
        return -r_integer_cmp_float(b, a.d);
    }
    if (r_floating(b)) return r_integer_cmp_float(a, b.d);
    if (a.tag == R_NUM && b.tag == R_NUM) return (a.n > b.n) - (a.n < b.n);
    if (a.tag == R_NUM && a.n < 0) return -1;
    if (b.tag == R_NUM && b.n < 0) return 1;
    return (r_bits(a) > r_bits(b)) - (r_bits(a) < r_bits(b));
}

static double r_as_double(V v) {
    if (r_floating(v)) return v.d;
    return v.tag == R_UINT ? (double)v.w : (double)v.n;
}

V r_mixed_math(V a, V b, char op) {
    if (r_floating(a) || r_floating(b)) {
        if ((!r_integral(a) && !r_floating(a)) || (!r_integral(b) && !r_floating(b))) return r_nil();
        double x = r_as_double(a), y = r_as_double(b), z;
        switch (op) {
            case '+': z = x + y; break;
            case '-': z = x - y; break;
            case '*': z = x * y; break;
            case '/': if (y == 0) return r_nil(); z = x / y; break;
            default: return r_nil();
        }
        return a.tag == R_F64 || b.tag == R_F64 ? r_float(z) : r_float32(z);
    }
    if (!r_integral(a) || !r_integral(b) ||
        (a.tag == R_NUM && a.n < 0) || (b.tag == R_NUM && b.n < 0)) return r_nil();
    uint64_t x = r_bits(a), y = r_bits(b);
    switch (op) {
        case '+': return x > UINT64_MAX - y ? r_nil() : r_u(x + y);
        case '-': return x < y ? r_nil() : r_u(x - y);
        case '*': return y && x > UINT64_MAX / y ? r_nil() : r_u(x * y);
        case '/': return y ? r_u(x / y) : r_nil();
        case '%': return y ? r_u(x % y) : r_nil();
        default: return r_nil();
    }
}

// Parse the unsigned magnitude so both INT64_MIN and UINT64_MAX are valid.
static V r_decimal(V v, int unsign) {
    if (v.tag <= 1) return r_nil();
    int negative = v.s[0] == '-';
    if (negative && unsign) return r_nil();
    size_t i = negative || v.s[0] == '+';
    if (i == r_len(v)) return r_nil();
    uint64_t n, limit = unsign ? UINT64_MAX : (uint64_t)INT64_MAX + negative;
    if (!r_digits(v.s + i, r_len(v) - i, limit, &n)) return r_nil();
    if (unsign) return r_u(n);
    if (n > INT64_MAX) return r_i(INT64_MIN);
    return r_i(negative ? -(int64_t)n : (int64_t)n);
}
V r_parse_int(V v) {
    if (v.tag == R_UINT) return v.w <= INT64_MAX ? r_i((int64_t)v.w) : r_nil();
    if (v.tag == R_BOOL) return r_i(v.n);
    if (r_floating(v)) {
        if (v.d < -9223372036854775808.0 || v.d >= 9223372036854775808.0) return r_nil();
        int64_t n = (int64_t)v.d;
        return (double)n == v.d ? r_i(n) : r_nil();
    }
    return r_decimal(v, 0);
}
V r_u64(V v) {
    if (v.tag == R_UINT) return v;
    if (v.tag == R_NUM || v.tag == R_BOOL) return v.n < 0 ? r_nil() : r_u((uint64_t)v.n);
    if (r_floating(v)) {
        if (v.d < 0 || v.d >= 18446744073709551616.0) return r_nil();
        uint64_t n = (uint64_t)v.d;
        return (double)n == v.d ? r_u(n) : r_nil();
    }
    return r_decimal(v, 1);
}
V r_bool(V v) {
    if (v.tag == R_BOOL) return v;
    if (r_integral(v) && r_bits(v) <= 1) return r_boolean((int)r_bits(v));
    if (v.tag == 2 && (v.s[0] == '0' || v.s[0] == '1')) return r_boolean(v.s[0] == '1');
    if (v.tag == 5 && !memcmp(v.s, "true", 4)) return r_boolean(1);
    if (v.tag == 6 && !memcmp(v.s, "false", 5)) return r_boolean(0);
    return r_nil();
}
V r_f64(V v) {
    if (r_floating(v) || r_integral(v)) return r_float(r_as_double(v));
    if (v.tag <= 1) return r_nil();
    // strtod needs a terminator, while RYPE slices can end within a string.
    size_t n = r_len(v);
    for (size_t i = 0; i < n; ++i) {
        char c = v.s[i];
        if ((c < '0' || c > '9') && c != '-' && c != '+' && c != '.' && c != 'E' && c != 'e')
            return r_nil();
    }
    char local[96], *buf = n < sizeof local ? local : malloc(n + 1), *end;
    if (!buf) r_panic("out of memory");
    memcpy(buf, v.s, n);
    buf[n] = 0;
    errno = 0;
    double d = strtod(buf, &end);
    int valid = end == buf + n && !(errno == ERANGE && d == 0);
    if (buf != local) free(buf);
    return valid ? r_float(d) : r_nil();
}
V r_f32(V v) {
    V d = r_f64(v);
    return d.tag == R_F64 ? r_float32(d.d) : r_nil();
}

// Constructed strings, UTF-8 arguments and maps share an arena. Arithmetic
// and input slices make no additional heap allocations.
typedef struct RBlock {
    struct RBlock *prev;
    size_t used, capacity;
    unsigned char data[];
} RBlock;
// A scope owns its arena, mutable objects and array slots independently.
// Its bookkeeping lives off the C stack so a trapped call can still unwind.
typedef struct RObject { struct RObject *next; } RObject;
R_TLS RScope *r_scope;
R_TLS RScope r_scope_frames[R_SCOPE_FRAMES];
static R_TLS RBlock *r_blocks;
static R_TLS RObject *r_objects;
static void *r_alloc_at(RScope *owner, size_t size) {
    RBlock **head = owner ? &owner->blocks : &r_blocks;
    if (size > SIZE_MAX - 64) r_panic("allocation too large");
    size = (size + 7) & ~(size_t)7;
    if (!*head || size > (*head)->capacity - (*head)->used) {
        size_t cap = size > 16384 ? size : 16384;
        RBlock *p = (RBlock *)malloc(sizeof(RBlock) + cap);
        if (!p) r_panic("out of memory");
        p->prev = *head;
        p->used = 0;
        p->capacity = cap;
        *head = p;
    }
    void *result = (*head)->data + (*head)->used;
    (*head)->used += size;
    return result;
}
static void *r_alloc(size_t size) { return r_alloc_at(r_scope, size); }
static void r_drop_blocks(RBlock *head) {
    while (head) {
        RBlock *prev = head->prev;
        free(head);
        head = prev;
    }
}
// An escaping table or record must retain its address for existing aliases.
// Only these mutable scoped objects use individual allocations. The first
// member of both objects is their owner, updated before tracing children.
static void *r_object(size_t bytes) {
    if (!r_scope) return memset(r_alloc(bytes), 0, bytes);
    if (bytes > SIZE_MAX - sizeof(RObject)) r_panic("object too large");
    RObject *entry = calloc(1, sizeof(RObject) + bytes);
    if (!entry) r_panic("out of memory");
    entry->next = r_scope->objects;
    r_scope->objects = entry;
    void *value = entry + 1;
    *(RScope **)value = r_scope;
    return value;
}
void r_scope_overflow(void) {
    if (r_scope->depth == UINT_MAX) r_panic("scope depth exceeded");
    RScope *frame = calloc(1, sizeof *frame);
    if (!frame) r_panic("out of memory");
    frame->parent = r_scope;
    frame->depth = r_scope->depth + 1;
    frame->arrays = UINT32_MAX;
    r_scope = frame;
}

R_TLS RArray **r_arrays;
R_TLS uint32_t r_array_used;
static R_TLS uint32_t r_array_free = UINT32_MAX;
static R_TLS size_t r_array_capacity;
// Slots are stable but reusable. Remove a slot before it can be reused so
// explicit free() neither leaves cleanup work nor releases a new occupant.
static void r_array_move(uint32_t index, RScope *owner) {
    RArray *a = r_array_slot(index);
    if (a->scope) {
        if (a->prevScoped == UINT32_MAX) a->scope->arrays = a->nextScoped;
        else r_array_slot(a->prevScoped)->nextScoped = a->nextScoped;
        if (a->nextScoped != UINT32_MAX) r_array_slot(a->nextScoped)->prevScoped = a->prevScoped;
    }
    a->scope = owner;
    if (owner) {
        a->prevScoped = UINT32_MAX;
        a->nextScoped = owner->arrays;
        if (a->nextScoped != UINT32_MAX) r_array_slot(a->nextScoped)->prevScoped = index;
        owner->arrays = index;
    }
}
static uint32_t r_take_slot(void) {
    if (r_array_free != UINT32_MAX) {
        uint32_t index = r_array_free;
        RArray *a = r_array_slot(index);
        r_array_free = a->next;
        ++a->generation;
        return index;
    }
    if (r_array_used == UINT32_MAX) return UINT32_MAX;
    if (r_array_used % R_ARRAY_PAGE == 0) {
        size_t page = r_array_used / R_ARRAY_PAGE;
        if (page == r_array_capacity) {
            size_t capacity = page ? page * 2 : 4;
            RArray **pages = realloc(r_arrays, capacity * sizeof *pages);
            if (!pages) return UINT32_MAX;
            r_arrays = pages;
            r_array_capacity = capacity;
        }
        r_arrays[page] = malloc(R_ARRAY_PAGE * sizeof(RArray));
        if (!r_arrays[page]) return UINT32_MAX;
    }
    r_array_slot(r_array_used)->generation = 1;
    return r_array_used++;
}
static V r_new_array(int type, size_t count, int dynamic) {
#define R_WIDTH(name, native, load, field) sizeof(native),
    static const unsigned char widths[] = {R_ARRAY_SCALARS(R_WIDTH) sizeof(V), sizeof(V)};
#undef R_WIDTH
    if (type < 0) return r_nil();
    unsigned char width = type > RA_any ? sizeof(V) : widths[type];
    if (count > (uint64_t)INT64_MAX / width || count > SIZE_MAX / width) return r_nil();
    // Keep even a zero-length buffer distinguishable from a freed handle.
    void *data = calloc(count ? count : 1, width);
    if (!data) return r_nil();
    uint32_t index = r_take_slot();
    if (index == UINT32_MAX) { free(data); return r_nil(); }
    RArray *a = r_array_slot(index);
    a->data = data;
    a->count = count;
    a->scope = NULL;
    if (r_scope) r_array_move(index, r_scope);
    a->type = type;
    a->width = width;
    a->dynamic = (unsigned char)dynamic;
    V result;
    result.tag = R_ARRAY;
    result.w = ((uint64_t)a->generation << 32) | index;
    return result;
}
V r_array(int type, size_t count) {
    return r_new_array(type, count, 0);
}
V r_array_init(int type, size_t count, ...) {
    V array = r_array(type, count);
    RArray *a = r_live_array(array);
    if (!a) return r_nil();
    va_list ap;
    va_start(ap, count);
    for (size_t i = 0; i < count; ++i) {
        V value = va_arg(ap, V);
        if (!r_store(a, i, &value)) {
            va_end(ap);
            bi_free(array);
            return r_nil();
        }
    }
    va_end(ap);
    return array;
}
V bi_alloc(V length) {
    return r_new_array(RA_u8, r_offset(length), 1);
}
V bi_free(V buffer) {
    if (buffer.tag == R_BORROW) return r_nil();
    RArray *a = r_live_array(buffer);
    if (!a) return r_nil();
    if (a->scope) r_array_move((uint32_t)buffer.w, NULL);
    free(a->data);
    a->data = NULL;
    // Retire a slot before its generation can wrap back to an old handle.
    if (a->generation != UINT32_MAX) {
        a->next = r_array_free;
        r_array_free = (uint32_t)buffer.w;
    }
    return r_boolean(1);
}
V bi_resize(V buffer, V length) {
    RArray *a = r_live_array(buffer);
    size_t n = r_offset(length);
    if (!a || !a->dynamic || n == SIZE_MAX) return r_nil();
    if (n == a->count) return buffer;
    unsigned char *data = realloc(a->data, n ? n : 1);
    if (!data) return r_nil(); // original buffer is still usable
    if (n > a->count) memset(data + a->count, 0, n - a->count);
    a->data = data;
    a->count = n;
    return buffer;
}
V bi_copy(V dest, V destIndex, V src, V srcIndex, V count) {
    RArray *a = r_live_array(dest), *b = r_live_array(src);
    size_t i = r_offset(destIndex), j = r_offset(srcIndex), n = r_offset(count);
    if (!a || !b || a->type != b->type || i > a->count || j > b->count ||
        n > a->count - i || n > b->count - j) return r_nil();
    if (a == b && i == j) return dest;
    memmove((unsigned char *)a->data + i * a->width,
            (unsigned char *)b->data + j * b->width, n * a->width);
    if (a->type > RA_any) {
        // Move the handles first so overlapping copies see the original range.
        V *items = (V *)a->data + i;
        for (size_t k = 0; k < n; ++k)
            items[k] = r_record_copy(items[k], a->type - RA_any);
    }
    if (r_scope && a->scope != r_scope && a->type >= RA_string) {
        V *items = (V *)a->data + i;
        for (size_t k = 0; k < n; ++k) items[k] = r_scope_store(items[k], a->scope);
    }
    return dest;
}
V bi_fill(V buffer, V value) {
    RArray *a = r_live_array(buffer);
    if (!a) return r_nil();
    if (!a->count) return buffer;
    if (a->type > RA_any) {
        for (size_t k = 0; k < a->count; ++k) {
            V item = value;
            if (!r_store(a, k, &item)) return r_nil();
        }
        return buffer;
    }
    if (!r_store(a, 0, &value)) return r_nil();
    unsigned char *data = a->data;
    if (a->width == 1) memset(data, data[0], a->count);
    else {
        size_t size = a->count * a->width;
        for (size_t filled = a->width; filled < size; filled *= 2)
            memcpy(data + filled, data, filled < size - filled ? filled : size - filled);
    }
    return buffer;
}

// String slices are length-delimited and may not end in a NUL. Windows
// needs a UTF-16 path. POSIX accepts the original UTF-8 bytes.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
static FILE *r_open_binary(V path, int writing) {
    if (path.tag <= 1 || memchr(path.s, 0, r_len(path))) return NULL;
    size_t n = r_len(path);
#ifdef _WIN32
    if (n > INT_MAX) return NULL;
    wchar_t *name = malloc((n + 1) * sizeof *name);
    if (!name) return NULL;
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.s, (int)n, name, (int)n);
    name[length] = 0;
    FILE *file = length ? _wfopen(name, writing ? L"wb" : L"rb") : NULL;
#else
    char *name = malloc(n + 1);
    if (!name) return NULL;
    memcpy(name, path.s, n);
    name[n] = 0;
    FILE *file = fopen(name, writing ? "wb" : "rb");
#endif
    free(name);
    return file;
}
V bi_readBytes(V path) {
    FILE *file = r_open_binary(path, 0);
    if (!file) return r_nil();
#ifdef _WIN32
    int64_t n = _fseeki64(file, 0, SEEK_END) ? -1 : _ftelli64(file);
#else
    int64_t n = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
#endif
    if (n < 0 || fseek(file, 0, SEEK_SET)) { fclose(file); return r_nil(); }
    V buffer = bi_alloc(r_i(n));
    RArray *a = r_live_array(buffer);
    int ok = a && fread(a->data, 1, a->count, file) == a->count &&
             fgetc(file) == EOF && !ferror(file);
    if (fclose(file) || !ok) { bi_free(buffer); return r_nil(); }
    return buffer;
}
V bi_writeBytes(V path, V buffer) {
    RArray *a = r_live_array(buffer);
    // Never write the process addresses in string or any slots.
    if (!a || a->type >= RA_string) return r_nil();
    FILE *file = r_open_binary(path, 1);
    if (!file) return r_nil();
    size_t n = a->count * a->width;
    int ok = fwrite(a->data, 1, n, file) == n;
    return fclose(file) == 0 && ok ? r_boolean(1) : r_nil();
}
void r_scope_drain(RScope *frame) {
    while (frame->arrays != UINT32_MAX) {
        uint32_t index = frame->arrays;
        V buffer;
        buffer.tag = R_ARRAY;
        buffer.w = ((uint64_t)r_array_slot(index)->generation << 32) | index;
        bi_free(buffer);
    }
    while (frame->objects) {
        RObject *entry = frame->objects;
        frame->objects = entry->next;
        RScope *owner = *(RScope **)(entry + 1);
        if (owner == frame) free(entry);
        else {
            RObject **head = owner ? &owner->objects : &r_objects;
            entry->next = *head;
            *head = entry;
        }
    }
    r_drop_blocks(frame->blocks);
    r_scope = frame->parent;
    if (frame->depth > R_SCOPE_FRAMES) free(frame);
    else frame->blocks = NULL; // The array and object lists are already empty.
}
V r_scope_keep_n(V value, unsigned count) {
    RScope *target = r_scope;
    while (count--) target = target->parent;
    return r_scope_store(value, target);
}
V r_scope_unwind(V result, unsigned count) {
    V value = r_scope_keep_n(result, count);
    while (count--) r_scope_end();
    return value;
}
static void r_cleanup(void) {
    while (r_scope) r_scope_end();
    for (uint32_t i = 0; i < r_array_used; ++i) free(r_array_slot(i)->data);
    for (size_t i = 0; i * R_ARRAY_PAGE < r_array_used; ++i) free(r_arrays[i]);
    free(r_arrays);
    r_arrays = NULL;
    r_array_capacity = r_array_used = 0;
    r_array_free = UINT32_MAX;
    while (r_objects) {
        RObject *next = r_objects->next;
        free(r_objects);
        r_objects = next;
    }
    r_drop_blocks(r_blocks);
    r_blocks = NULL;
}
// Enough significant digits for each floating type to round-trip.
static int r_number_text(V v, char buf[64]) {
    int n;
    if (v.tag == R_UINT) n = snprintf(buf, 64, "%" PRIu64, v.w);
    else if (r_floating(v)) n = snprintf(buf, 64, v.tag == R_F32 ? "%.9g" : "%.17g", v.d);
    else n = snprintf(buf, 64, "%" PRId64, v.n);
    if (n < 0 || n >= 64) r_panic("invalid number format");
    return n;
}
V bi_str(V v) {
    if (v.tag > 0) return v;
    if (r_integral(v) || r_floating(v)) {
        char buf[64];
        int n = r_number_text(v, buf);
        return r_view((char *)memcpy(r_alloc(n), buf, n), n);
    }
    if (v.tag == R_BOOL) return v.n ? r_lit("true") : r_lit("false");
    if (v.tag == R_TABLE) return r_lit("<table>");
    if (v.tag == R_ARRAY || v.tag == R_BORROW) return r_lit("<array>");
    if (v.tag == R_STRUCT || r_inline_variant(v)) return r_lit("<struct>");
    if (v.tag == R_REF) return r_lit("<ref>");
    if (v.tag == R_VOID) return r_lit("");
    return r_lit("NILE");
}
V bi_cat(int count, ...) {
    va_list ap;
    size_t n = 0;
    va_start(ap, count);
    for (int i = 0; i < count; ++i) {
        V s = va_arg(ap, V);
        if (s.tag <= 0 || r_len(s) > INT64_MAX - 1 - n) r_panic("invalid string size");
        n += r_len(s);
    }
    va_end(ap);
    if (!n) return r_lit("");
    char *dst = (char *)r_alloc(n), *p = dst;
    va_start(ap, count);
    for (int i = 0; i < count; ++i) {
        V s = va_arg(ap, V);
        memcpy(p, s.s, r_len(s));
        p += r_len(s);
    }
    va_end(ap);
    return r_view(dst, n);
}

V r_record_shape(size_t type, size_t count, const char *nested) {
    if (type > UINT32_MAX || count > UINT32_MAX ||
        count > (SIZE_MAX - sizeof(RRecord)) / sizeof(V)) r_panic("record too large");
    size_t bytes = sizeof(RRecord) + count * sizeof(V);
    RRecord *record = r_object(bytes);
    record->type = (uint32_t)type;
    record->count = (uint32_t)count;
    record->nested = nested;
    V v;
    v.tag = R_STRUCT;
    v.ptr = record;
    return v;
}
V r_record(size_t type, size_t count) { return r_record_shape(type, count, NULL); }
V r_record_copy(V src, size_t type) {
    if (r_inline_variant(src)) return r_variant_check(src, type);
    if (src.tag != R_STRUCT) return r_nil();
    RRecord *record = src.ptr;
    if (record->type != type) return r_nil();
    V copy = r_record_shape(type, record->count, record->nested);
    V *fields = ((RRecord *)copy.ptr)->fields;
    memcpy(fields, record->fields, record->count * sizeof(V));
    // Only statically nested fields have value semantics. In particular, an
    // 'any' field can point back to its owner and must not be followed here.
    if (record->nested) {
        r_enter();
        for (size_t i = 0; i < record->count; ++i) {
            if (record->nested[i] == '1' && fields[i].tag == R_STRUCT)
                fields[i] = r_record_copy(fields[i], ((RRecord *)fields[i].ptr)->type);
        }
        return r_leave(copy);
    }
    return copy;
}
typedef struct { V key, value; } RSlot;
struct RTable { RScope *scope; size_t used, capacity; RSlot *slots; };
// Follow only edges into shorter-lived storage. An object's new owner doubles
// as its visited mark, so cycles and shared subgraphs require no recursion.
typedef struct RVisit { V value; struct RVisit *next; } RVisit;
static int r_younger(RScope *source, RScope *target) {
    return source && (!target || source->depth > target->depth);
}
static V r_retain(V value, RScope *owner, RVisit **work) {
    if (value.tag > 0) {
        size_t n = r_len(value);
        if (!n) return r_lit("");
        // Strings may be views into an arena, a literal or host memory.
        // A slice only needs its own bytes to outlive a younger arena.
        for (RScope *s = r_scope; s != owner; s = s->parent) {
            for (RBlock *b = s->blocks; b; b = b->prev) {
                if ((uintptr_t)value.s - (uintptr_t)b->data < b->used)
                    return r_view(memcpy(r_alloc_at(owner, n), value.s, n), n);
            }
        }
        return value;
    }
    if (value.tag == R_ARRAY) {
        RArray *a = r_live_array(value);
        if (!a || !r_younger(a->scope, owner)) return value;
        r_array_move((uint32_t)value.w, owner);
        if (a->type < RA_string || !a->count) return value;
    } else if (value.tag == R_STRUCT) {
        RRecord *record = value.ptr;
        if (!r_younger(record->scope, owner)) return value;
        record->scope = owner;
    } else if (value.tag == R_TABLE) {
        RTable *t = value.table;
        if (!r_younger(t->scope, owner)) return value;
        t->scope = owner;
        if (!t->capacity) return value;
        size_t bytes = t->capacity * sizeof(RSlot);
        t->slots = memcpy(r_alloc_at(owner, bytes), t->slots, bytes);
    } else return value;
    RVisit *node = r_alloc(sizeof *node);
    node->value = value;
    node->next = *work;
    *work = node;
    return value;
}
V r_promote(V value, RScope *owner) {
    RVisit *work = NULL;
    V result = r_retain(value, owner, &work);
    while (work) {
        V v = work->value;
        work = work->next;
        if (v.tag == R_TABLE) {
            RTable *t = v.table;
            for (size_t i = 0; i < t->capacity; ++i) {
                RSlot *slot = &t->slots[i];
                if (!slot->key.tag) continue;
                slot->key = r_retain(slot->key, owner, &work);
                slot->value = r_retain(slot->value, owner, &work);
            }
        } else {
            V *items;
            size_t count;
            if (v.tag == R_STRUCT) {
                RRecord *record = v.ptr;
                items = record->fields;
                count = record->count;
            } else {
                RArray *a = r_live_array(v);
                items = a->data;
                count = a->count;
            }
            for (size_t i = 0; i < count; ++i)
                items[i] = r_retain(items[i], owner, &work);
        }
    }
    return result;
}
V bi_table(void) {
    V v;
    v.tag = R_TABLE;
    v.table = r_object(sizeof(RTable));
    return v;
}
static RSlot *r_find(RTable *t, V key) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < r_len(key); ++i)
        h = (h ^ (unsigned char)key.s[i]) * 16777619u;
    size_t k = h & (t->capacity - 1);
    while (t->slots[k].key.tag && !r_eq(t->slots[k].key, key).n)
        k = (k + 1) & (t->capacity - 1);
    return &t->slots[k];
}
V bi_lookup(V map, V key) {
    if (map.tag != R_TABLE || key.tag <= 0 || !map.table->capacity) return r_nil();
    return r_find(map.table, key)->value;
}
V bi_put(V map, V key, V value) {
    if (map.tag != R_TABLE || key.tag <= 0) return r_nil();
    RTable *t = map.table;
    if (t->used * 4 >= t->capacity * 3) {
        size_t old = t->capacity;
        RSlot *prev = t->slots;
        t->capacity = old ? old * 2 : 4;
        if (t->capacity > SIZE_MAX / sizeof(RSlot)) r_panic("table too large");
        size_t bytes = t->capacity * sizeof(RSlot);
        t->slots = (RSlot *)memset(r_alloc_at(t->scope, bytes), 0, bytes);
        for (size_t k = 0; k < old; ++k)
            if (prev[k].key.tag) *r_find(t, prev[k].key) = prev[k];
    }
    RSlot *slot = r_find(t, key);
    if (!slot->key.tag) {
        ++t->used;
        slot->key = r_scope_store(key, t->scope);
    }
    slot->value = r_scope_store(value, t->scope);
    return value;
}
static R_TLS int r_argc;
static R_TLS const char *const *r_argv;
V bi_arg(V i) {
    size_t index = r_offset(i);
    if (index >= (size_t)r_argc) return r_nil();
    return r_argv[index] ? r_s(r_argv[index]) : r_nil();
}
V bi_print(V v) {
    if (r_integral(v) || r_floating(v)) {
        char buf[64];
        r_number_text(v, buf);
        puts(buf);
    } else {
        V s = bi_str(v);
        fwrite(s.s, 1, r_len(s), stdout);
        putchar('\n');
    }
    return r_void();
}

#ifndef RYPE_COMPILER
// Resolve on first use only. Keep one loader reference for each cached
// function, closing failed lookups and duplicate handles from racing callers.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
void *r_import(RImport *slot, const char *library, const char *symbol) {
    void *ready = InterlockedCompareExchangePointer(&slot->address, NULL, NULL);
    if (ready) return ready;
    int system = !strcmp(library, "c") || !strcmp(library, "m");
    HMODULE module = LoadLibraryExA(system ? "ucrtbase.dll" : library, NULL,
        LOAD_LIBRARY_SEARCH_SYSTEM32 | (system ? 0 : LOAD_LIBRARY_SEARCH_APPLICATION_DIR));
    if (!module) return NULL;
    void *fn = (void *)GetProcAddress(module, symbol);
    if (fn) ready = InterlockedCompareExchangePointer(&slot->address, fn, NULL);
    if (!fn || ready) FreeLibrary(module);
    return ready ? ready : fn;
}
#else
#include <dlfcn.h>
static inline void *r_import(RImport *slot, const char *library, const char *symbol) {
    void *ready = atomic_load(&slot->address);
    if (ready) return ready;
#ifdef __APPLE__
    if (!strcmp(library, "c") || !strcmp(library, "m")) library = "/usr/lib/libSystem.B.dylib";
#else
    if (!strcmp(library, "c")) library = "libc.so.6";
    if (!strcmp(library, "m")) library = "libm.so.6";
#endif
    void *module = dlopen(library, RTLD_NOW | RTLD_LOCAL);
    if (!module) return NULL;
    void *fn = dlsym(module, symbol);
    if (!fn || !atomic_compare_exchange_strong(&slot->address, &ready, fn))
        dlclose(module);
    return ready ? ready : fn;
}
#endif
#endif

#ifdef RYPE_COMPILER
static const char **r_paths, **r_sources;
static size_t r_filecount;
static FILE *r_output;
static int r_compiler;
static int r_library;
static size_t r_local_files;
static const char **r_modules;
static V bi_module(V i) {
    return i.tag == R_NUM && (uint64_t)i.n < r_filecount ? r_s(r_modules[i.n]) : r_nil();
}
static V bi_library(void) { return r_i(r_library); }
static V bi_local(V i) { return r_i(i.tag == R_NUM && (uint64_t)i.n < r_local_files); }
static V bi_compiler(void) { return r_i(r_compiler); }
static V bi_files(void) { return r_i((int64_t)r_filecount); }
static V bi_input(V i) {
    if (i.tag != R_NUM || (uint64_t)i.n >= r_filecount) return r_nil();
    return r_s(r_sources[i.n]);
}
// Only --exclude Unused retains output until all direct edges are known.
// Keep the original order of declarations, wrappers and definitions.
typedef struct RSection RSection;
typedef struct REdge { RSection *to; struct REdge *next; } REdge;
struct RSection { REdge *deps; RSection *pending; int used; };
typedef struct RPiece { V text; RSection *owner; struct RPiece *next; } RPiece;
static int r_prune;
static int r_needs_loader;
static V r_sections;
static RSection *r_current;
static RPiece *r_pieces, **r_tail = &r_pieces;
static RPiece *r_prototypes, **r_proto_tail = &r_prototypes;

static V bi_nativeHeader(V prototype) {
    if (r_output && r_library) {
        RPiece *piece = r_alloc_at(NULL, sizeof *piece);
        *piece = (RPiece){r_scope_keep(prototype), NULL, NULL};
        *r_proto_tail = piece;
        r_proto_tail = &piece->next;
    }
    return r_void();
}

static RSection *r_section(V name) {
    if (r_sections.tag == R_NIL) r_sections = r_scope_keep(bi_table());
    V id = bi_lookup(r_sections, name);
    if (id.tag == R_NUM) return (RSection *)(intptr_t)id.n;
    RSection *node = r_alloc_at(NULL, sizeof *node);
    *node = (RSection){0};
    bi_put(r_sections, name, r_i((intptr_t)node));
    return node;
}
static V bi_section(V name) {
    if (r_prune) r_current = r_section(name);
    return r_void();
}
static V bi_depend(V name) {
    if (!r_prune && r_truth(r_eq(name, r_lit("r_import")))) r_needs_loader = 1;
    if (r_prune && r_current) {
        REdge *edge = r_alloc_at(NULL, sizeof *edge);
        *edge = (REdge){r_section(name), r_current->deps};
        r_current->deps = edge;
    }
    return r_void();
}
static void r_write(V s) {
    if (r_output && s.tag > 0 && fwrite(s.s, 1, r_len(s), r_output) != r_len(s))
        r_panic("could not write generated code");
}
static V bi_emit(V s) {
    if (!r_prune) r_write(s);
    else {
        RPiece *piece = r_alloc_at(NULL, sizeof *piece);
        *piece = (RPiece){r_scope_keep(s), r_current, NULL};
        *r_tail = piece;
        r_tail = &piece->next;
    }
    return r_void();
}
static void r_finish(void) {
    if (!r_prune) return;
    RSection *stack = r_section(r_library ? r_lit("r_api") : r_lit("rf_main"));
    stack->used = 1;
    while (stack) {
        RSection *node = stack;
        stack = node->pending;
        for (REdge *edge = node->deps; edge; edge = edge->next) {
            RSection *next = edge->to;
            if (next->used) continue;
            next->used = 1;
            next->pending = stack;
            stack = next;
        }
    }
    r_needs_loader = r_section(r_lit("r_import"))->used;
    for (RPiece *p = r_pieces; p; p = p->next)
        if (!p->owner || p->owner->used) r_write(p->text);
}
static V bi_fail(V index, V offset, V msg) {
    size_t i = (size_t)index.n, line = 1, col = 1;
    if (i >= r_filecount) i = 0;
    const char *s = r_sources[i];
    for (size_t p = 0; s[p] && p < (size_t)offset.n; ++p) {
        if (s[p] == '\n') { ++line; col = 1; }
        else if ((s[p] & 192) != 128) ++col;
    }
    fprintf(stderr, "%s:%zu:%zu: error: %.*s\n", r_paths[i], line, col,
            (int)r_len(msg), msg.s);
    exit(1);
}
#endif
#if !defined(RYPE_COMPILER) && !defined(RYPE_LIBRARY)
V r_program(void);
static int r_run(void) {
    V result = r_program();
    if (result.tag != R_VOID) bi_print(result);
    r_cleanup();
    return 0;
}
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
int wmain(int argc, wchar_t **argv) {
    r_argc = argc - 1;
    const char **arguments = r_argc ? r_alloc(sizeof(char *) * r_argc) : NULL;
    r_argv = arguments;
    for (int i = 0; i < r_argc; ++i) {
        int n = WideCharToMultiByte(CP_UTF8, 0, argv[i+1], -1, NULL, 0, NULL, NULL);
        if (!n) r_panic("invalid command line argument");
        char *text = r_alloc(n);
        WideCharToMultiByte(CP_UTF8, 0, argv[i+1], -1, text, n, NULL, NULL);
        arguments[i] = text;
    }
    return r_run();
}
#else
int main(int argc, char **argv) {
    r_argc = argc - 1;
    r_argv = (const char *const *)(argv + 1);
    return r_run();
}
#endif
#endif

#endif

#if defined(RYPE_COMPILER) || defined(RYPE_LIBRARY)
#if defined(RYPE_COMPILER)
#define RYPE_DYNAMIC
#endif
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
/* ---- Public ABI (standalone copy for hosts in integrations/c/rype.h) ---- */
#ifndef RYPE_API_H
#define RYPE_API_H
#include <stdint.h>

// ABI 1. UTF-8, null terminated. A null argument is NILE. Free a non-null
// result with the same library's rype_free, even when the call failed.
enum {
    RYPE_NIL = 0, RYPE_INT = 1, RYPE_STRING = 2, RYPE_VOID = 3,
    RYPE_NOT_FOUND = -1, RYPE_ARITY = -2, RYPE_ARGUMENT = -3,
    RYPE_RESULT = -4, RYPE_RUNTIME = -5
};
typedef int32_t (*rype_call_fn)(const char *, int32_t, const char *const *, char **);
typedef void (*rype_free_fn)(char *);
typedef const char *(*rype_exports_fn)(void);

#if !defined(RYPE_DYNAMIC)
#ifdef __cplusplus
extern "C" {
#endif
#if defined(RYPE_STATIC)
#define RYPE_API
#elif defined(_WIN32) && defined(RYPE_LIBRARY)
#define RYPE_API __declspec(dllexport)
#elif defined(_WIN32)
#define RYPE_API __declspec(dllimport)
#elif defined(__GNUC__) || defined(__clang__)
#define RYPE_API __attribute__((visibility("default")))
#else
#define RYPE_API
#endif
RYPE_API int32_t rype_call(const char *name, int32_t count, const char *const *args, char **out);
RYPE_API void rype_free(char *out);
RYPE_API const char *rype_exports(void); // borrowed, newline-delimited Name/arity
#ifdef __cplusplus
}
#endif

#else
// Define RYPE_DYNAMIC before including this header to open by path.
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
typedef struct rype_library {
#ifdef _WIN32
    HMODULE handle;
#else
    void *handle;
#endif
    rype_call_fn call;
    rype_free_fn release;
    rype_exports_fn exports;
} rype_library;

static inline void rype_close(rype_library *lib) {
#ifdef _WIN32
    if (lib->handle) FreeLibrary(lib->handle);
#else
    if (lib->handle) dlclose(lib->handle);
#endif
    memset(lib, 0, sizeof *lib);
}
#ifdef _WIN32
static inline int rype_open(rype_library *lib, const wchar_t *filename) {
    if (!filename || !*filename || !lib || lib->handle) return 0;
    DWORD length = GetFullPathNameW(filename, 0, NULL, NULL);
    if (!length) return 0;
    wchar_t *absolute = (wchar_t *)HeapAlloc(GetProcessHeap(), 0, length * sizeof(wchar_t));
    if (!absolute) return 0;
    DWORD n = GetFullPathNameW(filename, length, absolute, NULL);
    if (n && n < length)
        lib->handle = LoadLibraryExW(absolute, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    HeapFree(GetProcessHeap(), 0, absolute);
    if (!lib->handle) return 0;
    lib->call = (rype_call_fn)(void *)GetProcAddress(lib->handle, "rype_call");
    lib->release = (rype_free_fn)(void *)GetProcAddress(lib->handle, "rype_free");
    lib->exports = (rype_exports_fn)(void *)GetProcAddress(lib->handle, "rype_exports");
#else
static inline int rype_open(rype_library *lib, const char *filename) {
    // Require an explicit path, bypassing the dynamic linker's search list.
    if (!filename || !strchr(filename, '/') || !lib || lib->handle) return 0;
    lib->handle = dlopen(filename, RTLD_NOW | RTLD_LOCAL);
    if (!lib->handle) return 0;
    lib->call = (rype_call_fn)dlsym(lib->handle, "rype_call");
    lib->release = (rype_free_fn)dlsym(lib->handle, "rype_free");
    lib->exports = (rype_exports_fn)dlsym(lib->handle, "rype_exports");
#endif
    if (lib->call && lib->release && lib->exports) return 1;
    rype_close(lib);
    return 0;
}
#endif
#endif

#endif

#if defined(RYPE_LIBRARY)
static void r_reset(void);
static const char *r_export_list(void);
static int r_dispatch(const char *name, int argc, V *out);

/* ---- Library entry points ---- */
static int32_t r_native_finish(int32_t status) {
    r_reset();
    r_depth = 0;
    if (r_blocks || r_arrays || r_scope || r_objects) r_cleanup();
    return status;
}

RYPE_API void rype_free(char *out) { free(out); }
RYPE_API const char *rype_exports(void) { return r_export_list(); }

static int r_copy_out(int kind, const char *text, size_t size, char **out) {
    char *copy = malloc(size + 1);
    if (!copy) return RYPE_RUNTIME;
    memcpy(copy, text, size);
    copy[size] = 0;
    *out = copy;
    return kind;
}

static int r_error(int kind, const char *message, char **out) {
    return r_copy_out(kind, message, strlen(message), out);
}

static int r_utf8(const char *text, size_t size) {
    const unsigned char *s = (const unsigned char *)text;
    for (size_t i = 0; i < size;) {
        unsigned first = s[i++];
        if (!first) return 0; // Embedded NUL cannot cross a C string interface.
        if (first < 0x80) continue;
        if (first < 0xc2 || first > 0xf4) return 0;
        unsigned tails = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (size - i < tails) return 0;
        // Reject overlong encodings, surrogates and values above U+10FFFF.
        if ((first == 0xe0 && s[i] < 0xa0) || (first == 0xed && s[i] >= 0xa0) ||
            (first == 0xf0 && s[i] < 0x90) || (first == 0xf4 && s[i] >= 0x90)) return 0;
        while (tails--) if ((s[i++] & 0xc0) != 0x80) return 0;
    }
    return 1;
}

static int r_invoke(const char *name, int count, const char *const *args, char **out) {
    // A panic unwinds this call only. A host application must never be exited.
    if (setjmp(r_trap)) return r_error(RYPE_RUNTIME, r_fault, out);
    r_argc = count;
    r_argv = args;
    V result = r_nil();
    int status = r_dispatch(name, count, &result);
    if (status == RYPE_NOT_FOUND) return r_error(status, "unknown public RYPE function", out);
    if (status == RYPE_ARITY) return r_error(status, "incorrect RYPE argument count", out);
    if (result.tag == R_NIL) return RYPE_NIL;
    if (result.tag == R_VOID) return RYPE_VOID;
    if (r_integral(result) || r_floating(result) || result.tag == R_BOOL) {
        // ABI 1 hosts expect signed 64-bit integers. Preserve other numbers
        // losslessly as decimal strings instead of truncating their values.
        int kind = r_floating(result) || (result.tag == R_UINT && result.w > INT64_MAX)
                 ? RYPE_STRING : RYPE_INT;
        char digits[64];
        int length = r_number_text(result, digits);
        return r_copy_out(kind, digits, length, out);
    }
    if (result.tag < 0)
        return r_error(RYPE_RESULT, "only scalar values can cross the RYPE interface", out);
    if (!r_utf8(result.s, r_len(result)))
        return r_error(RYPE_RESULT, "the returned slice must be UTF-8 without NUL", out);
    return r_copy_out(RYPE_STRING, result.s, r_len(result), out);
}

RYPE_API int32_t rype_call(const char *name, int32_t count, const char *const *args, char **out) {
    if (!out) return RYPE_ARGUMENT;
    *out = NULL;
    if (!name || !*name || !r_utf8(name, strlen(name)) || count < 0 || (count && !args))
        return r_error(RYPE_ARGUMENT, "invalid RYPE call arguments", out);
    for (int i = 0; i < count; ++i)
        if (args[i] && !r_utf8(args[i], strlen(args[i])))
            return r_error(RYPE_ARGUMENT, "argument is not valid UTF-8", out);
    int result = r_invoke(name, count, args, out);
    r_argc = 0;
    r_argv = NULL;
    return r_native_finish(result);
}

#endif
