// SPDX-FileCopyrightText: Copyright 2026 simplysanatori
// SPDX-License-Identifier: GPL-2.0-or-later

// DXBC to SPIR-V for LSFG's 25 compute shaders: see lsfg_dxbc.h.
//
// How it works: one pass over the bytecode. A temp register's component is the SPIR-V value last
// written to it, with the type it was written as (32-bit float, 16-bit float, raw 32 bits or
// bool), so there are no register variables and no needless conversions; where an if ends, a phi
// joins the components its branches left different. min16float is kept: an instruction whose
// result and sources are min16float runs in 16 bits, one that mixes them runs in 32 and its result
// is narrowed.
//
// The token layout is the one Microsoft documents (d3d11TokenizedProgramFormat.hpp and the
// Direct3D 11.3 functional spec). No code from there or from another translator is in here.
#include "lsfg_dxbc.h"

#include <stdlib.h>
#include <string.h>

enum {
    MAX_SHEX_BYTES = 1 << 18,
    MAX_CHUNKS = 64,
    MAX_TEMPS = 64,
    MAX_IF = 16,
    MAX_CB_REGS = 3, // lsfg_chain.c binds 48 bytes
    MAX_SAMPLERS = 2,
    MAX_TEXTURES = 6,
    MAX_UAVS = 7,
    DECL_SLOTS = 1 << 13,
};

// SPIR-V, only what is emitted
enum {
    OP_EXT_INST_IMPORT = 11,
    OP_EXT_INST = 12,
    OP_MEMORY_MODEL = 14,
    OP_ENTRY_POINT = 15,
    OP_EXECUTION_MODE = 16,
    OP_CAPABILITY = 17,
    OP_TYPE_VOID = 19,
    OP_TYPE_BOOL = 20,
    OP_TYPE_INT = 21,
    OP_TYPE_FLOAT = 22,
    OP_TYPE_VECTOR = 23,
    OP_TYPE_IMAGE = 25,
    OP_TYPE_SAMPLER = 26,
    OP_TYPE_SAMPLED_IMAGE = 27,
    OP_TYPE_ARRAY = 28,
    OP_TYPE_STRUCT = 30,
    OP_TYPE_POINTER = 32,
    OP_TYPE_FUNCTION = 33,
    OP_CONSTANT_TRUE = 41,
    OP_CONSTANT_FALSE = 42,
    OP_CONSTANT = 43,
    OP_CONSTANT_COMPOSITE = 44,
    OP_FUNCTION = 54,
    OP_FUNCTION_END = 56,
    OP_VARIABLE = 59,
    OP_LOAD = 61,
    OP_STORE = 62,
    OP_ACCESS_CHAIN = 65,
    OP_DECORATE = 71,
    OP_MEMBER_DECORATE = 72,
    OP_VECTOR_SHUFFLE = 79,
    OP_COMPOSITE_CONSTRUCT = 80,
    OP_COMPOSITE_EXTRACT = 81,
    OP_SAMPLED_IMAGE = 86,
    OP_IMAGE_SAMPLE_EXPLICIT_LOD = 88,
    OP_IMAGE_WRITE = 99,
    OP_IMAGE_QUERY_SIZE_LOD = 103,
    OP_IMAGE_QUERY_LEVELS = 106,
    OP_CONVERT_S_TO_F = 111,
    OP_CONVERT_U_TO_F = 112,
    OP_F_CONVERT = 115,
    OP_BITCAST = 124,
    OP_S_NEGATE = 126,
    OP_F_NEGATE = 127,
    OP_I_ADD = 128,
    OP_F_ADD = 129,
    OP_I_MUL = 132,
    OP_F_MUL = 133,
    OP_U_DIV = 134,
    OP_F_DIV = 136,
    OP_U_MOD = 137,
    OP_DOT = 148,
    OP_LOGICAL_AND = 167,
    OP_SELECT = 169,
    OP_I_EQUAL = 170,
    OP_I_NOT_EQUAL = 171,
    OP_F_ORD_GREATER_EQUAL = 190,
    OP_SHIFT_RIGHT_LOGICAL = 194,
    OP_SHIFT_LEFT_LOGICAL = 196,
    OP_BITWISE_AND = 199,
    OP_CONTROL_BARRIER = 224,
    OP_PHI = 245,
    OP_SELECTION_MERGE = 247,
    OP_LABEL = 248,
    OP_BRANCH = 249,
    OP_BRANCH_CONDITIONAL = 250,
    OP_RETURN = 253,

    GLSL_F_ABS = 4,
    GLSL_EXP2 = 29,
    GLSL_LOG2 = 30,
    GLSL_N_MIN = 79,
    GLSL_N_MAX = 80,
    GLSL_N_CLAMP = 81,

    SC_UNIFORM_CONSTANT = 0,
    SC_INPUT = 1,
    SC_UNIFORM = 2,
    SC_WORKGROUP = 4,

    DEC_BLOCK = 2,
    DEC_ARRAY_STRIDE = 6,
    DEC_BUILTIN = 11,
    DEC_NON_READABLE = 25,
    DEC_BINDING = 33,
    DEC_DESCRIPTOR_SET = 34,
    DEC_OFFSET = 35,

    BUILTIN_LOCAL_ID = 27,
    BUILTIN_GLOBAL_ID = 28,

    FMT_UNKNOWN = 0,
    FMT_RGBA16F = 2,
    FMT_RGBA8 = 4,
    FMT_R8 = 15,
};

// DXBC opcodes, only what the shaders use
enum {
    DX_ADD = 0,
    DX_AND = 1,
    DX_DIV = 14,
    DX_DP3 = 16,
    DX_DP4 = 17,
    DX_ELSE = 18,
    DX_ENDIF = 21,
    DX_EXP = 25,
    DX_GE = 29,
    DX_IADD = 30,
    DX_IF = 31,
    DX_IEQ = 32,
    DX_IMAD = 35,
    DX_IMUL = 38,
    DX_INE = 39,
    DX_ISHL = 41,
    DX_ITOF = 43,
    DX_LOG = 47,
    DX_MAD = 50,
    DX_MIN = 51,
    DX_MAX = 52,
    DX_MOV = 54,
    DX_MOVC = 55,
    DX_MUL = 56,
    DX_RESINFO = 61,
    DX_RET = 62,
    DX_SAMPLE_L = 72,
    DX_UDIV = 78,
    DX_USHR = 85,
    DX_UTOF = 86,
    DX_DCL_RESOURCE = 88,
    DX_DCL_CB = 89,
    DX_DCL_SAMPLER = 90,
    DX_DCL_INPUT = 95,
    DX_DCL_TEMPS = 104,
    DX_DCL_GLOBAL_FLAGS = 106,
    DX_DCL_THREAD_GROUP = 155,
    DX_DCL_UAV_TYPED = 156,
    DX_DCL_TGSM_STRUCTURED = 160,
    DX_STORE_UAV_TYPED = 164,
    DX_LD_STRUCTURED = 167,
    DX_STORE_STRUCTURED = 168,
    DX_SYNC = 190,

    OPD_TEMP = 0,
    OPD_IMM32 = 4,
    OPD_SAMPLER = 6,
    OPD_RESOURCE = 7,
    OPD_CB = 8,
    OPD_NULL = 13,
    OPD_UAV = 30,
    OPD_TGSM = 31,
    OPD_THREAD_ID = 32,
    OPD_THREAD_ID_IN_GROUP = 34,

    DIM_TEXTURE2D = 3,
};

// A value's type. K_IMM: a constant whose 32 bits take the type of whoever reads it.
typedef enum { K_IMM = 0, K_U32, K_F32, K_F16, K_BOOL } kind_t;

// One component. Constants (`n` 0) have their bits in `id`; else component `c` of the `n`-vector
// `id` (a scalar if n is 1).
typedef struct {
    uint32_t id;
    uint8_t kind, n, c;
} val_t;

typedef struct {
    uint32_t* w;
    size_t n, cap;
} buf_t;

typedef struct {
    uint32_t type, id;
} res_id_t;

typedef struct {
    size_t then_end;      // where the then branch's last block ends in `body`
    uint32_t then_label;  // that block
    uint32_t else_label, merge_label;
    int in_else;
    val_t (*saved)[4];    // the registers before the if; then, in the else, the then branch's
} if_t;

typedef struct {
    // the bytecode
    const uint32_t* w;
    size_t nw;
    // the module
    int bad;
    int fp16;
    uint32_t storage_format;
    uint32_t next_id;
    buf_t deco, decls, body;
    uint32_t* slots; // DECL_SLOTS offsets + 1 into decls: types and constants are made once
    int nslots;
    uint32_t glsl;
    uint32_t iface[2];
    int niface;
    uint32_t group[3];
    uint32_t block; // the label of the block being written
    int queries;
    // resources
    val_t cb[MAX_CB_REGS][4];
    uint32_t cb_var;
    int cb_regs;
    uint32_t sampler[MAX_SAMPLERS], texture[MAX_TEXTURES], uav[MAX_UAVS];
    int nsamplers, ntextures, nuavs;
    uint32_t tgsm, tgsm_words, tgsm_count;
    uint32_t in_var[2], in_val[2]; // thread id, thread id in group
    // registers
    int ntemps;
    val_t (*r)[4];
    if_t ifs[MAX_IF];
    int nifs;
} ctx_t;

static int fail(ctx_t* c) {
    c->bad = 1;
    return 0;
}

// ---- Output -----------------------------------------------------------------------------------

static int buf_room(ctx_t* c, buf_t* b, size_t more) {
    if (c->bad) {
        return 0;
    }
    if (b->cap - b->n < more) {
        size_t cap = b->cap ? b->cap : 1024;
        while (cap - b->n < more) {
            cap *= 2;
        }
        uint32_t* w = (uint32_t*)realloc(b->w, cap * sizeof(uint32_t));
        if (!w) {
            return fail(c);
        }
        b->w = w;
        b->cap = cap;
    }
    return 1;
}

static void emit(ctx_t* c, buf_t* b, uint32_t op, const uint32_t* a, size_t n) {
    if (!buf_room(c, b, n + 1)) {
        return;
    }
    b->w[b->n++] = (uint32_t)(n + 1) << 16 | op;
    if (n) {
        memcpy(b->w + b->n, a, n * sizeof(uint32_t));
        b->n += n;
    }
}

#define EMIT(b, op, ...)                                                                           \
    do {                                                                                           \
        const uint32_t a_[] = {__VA_ARGS__};                                                       \
        emit(c, (b), (op), a_, sizeof(a_) / sizeof(a_[0]));                                        \
    } while (0)

static uint32_t new_id(ctx_t* c) {
    return c->next_id++;
}

// A type or constant: `type` 0 for types, whose first word is their id. The same one is returned
// for the same words.
static uint32_t decl(ctx_t* c, uint32_t op, uint32_t type, const uint32_t* a, size_t n) {
    if (c->bad) {
        return 0;
    }
    uint32_t h = op * 0x9E3779B1u ^ type;
    for (size_t i = 0; i < n; i++) {
        h = (h ^ a[i]) * 0x01000193u;
        h ^= h >> 15;
    }
    const size_t lead = type ? 3 : 2; // the op word, the type, the id
    uint32_t s = h & (DECL_SLOTS - 1);
    for (; c->slots[s]; s = (s + 1) & (DECL_SLOTS - 1)) {
        const uint32_t* d = c->decls.w + (c->slots[s] - 1);
        if (d[0] == ((uint32_t)(lead + n) << 16 | op) && (!type || d[1] == type) &&
            (!n || !memcmp(d + lead, a, n * sizeof(uint32_t)))) {
            return d[lead - 1];
        }
    }
    if (c->nslots >= DECL_SLOTS / 2 || !buf_room(c, &c->decls, lead + n)) {
        return (uint32_t)fail(c);
    }
    c->nslots++;
    c->slots[s] = (uint32_t)c->decls.n + 1;
    const uint32_t id = new_id(c);
    uint32_t* d = c->decls.w + c->decls.n;
    d[0] = (uint32_t)(lead + n) << 16 | op;
    if (type) {
        d[1] = type;
    }
    d[lead - 1] = id;
    if (n) {
        memcpy(d + lead, a, n * sizeof(uint32_t));
    }
    c->decls.n += lead + n;
    return id;
}

static uint32_t type_of(ctx_t* c, kind_t k, int n) {
    uint32_t t = 0;
    if (k == K_BOOL) {
        t = decl(c, OP_TYPE_BOOL, 0, NULL, 0);
    } else if (k == K_F32 || k == K_F16) {
        const uint32_t bits = k == K_F16 ? 16 : 32;
        t = decl(c, OP_TYPE_FLOAT, 0, &bits, 1);
    } else {
        const uint32_t a[2] = {32, 0};
        t = decl(c, OP_TYPE_INT, 0, a, 2);
    }
    if (n > 1) {
        const uint32_t a[2] = {t, (uint32_t)n};
        t = decl(c, OP_TYPE_VECTOR, 0, a, 2);
    }
    return t;
}

static uint32_t type_int32(ctx_t* c) { // signed, for sample offsets
    const uint32_t a[2] = {32, 1};
    return decl(c, OP_TYPE_INT, 0, a, 2);
}

static uint32_t pointer_to(ctx_t* c, uint32_t sc, uint32_t type) {
    const uint32_t a[2] = {sc, type};
    return decl(c, OP_TYPE_POINTER, 0, a, 2);
}

static uint32_t u32_const(ctx_t* c, uint32_t v) {
    return decl(c, OP_CONSTANT, type_of(c, K_U32, 1), &v, 1);
}

// ---- Constants --------------------------------------------------------------------------------

static uint32_t f2u(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

// 32-bit float bits to 16-bit ones, to the nearest, ties to even.
static uint32_t half_bits(uint32_t f) {
    const uint32_t sign = f >> 16 & 0x8000u;
    const uint32_t mag = f & 0x7FFFFFFFu;
    if (mag > 0x7F800000u) {
        return sign | 0x7E00u; // NaN
    }
    if (mag >= 0x477FF000u) {
        return sign | 0x7C00u; // rounds past 65504, or infinite
    }
    uint32_t m, shift, h;
    if (mag >= 0x38800000u) { // normal
        m = mag;
        shift = 13;
        h = (mag >> 13) - (112u << 10);
    } else {
        const uint32_t e = mag >> 23;
        if (e < 102) {
            return sign; // under half the smallest one
        }
        m = (mag & 0x7FFFFFu) | 0x800000u;
        shift = 126 - e;
        h = m >> shift;
    }
    const uint32_t rest = m & ((1u << shift) - 1), half = 1u << (shift - 1);
    if (rest > half || (rest == half && (h & 1))) {
        h++;
    }
    return sign | h;
}

static uint32_t half_to_f32(uint32_t h) {
    const uint32_t sign = (h & 0x8000u) << 16;
    uint32_t e = h >> 10 & 31, m = h & 0x3FFu;
    if (e == 31) {
        return sign | 0x7F800000u | m << 13;
    }
    if (!e) {
        if (!m) {
            return sign;
        }
        e = 1;
        while (!(m & 0x400u)) {
            m <<= 1;
            e--;
        }
        m &= 0x3FFu;
    }
    return sign | (e + 112) << 23 | m << 13; // e may have wrapped below 0: the sum is right
}

static val_t imm(kind_t k, uint32_t bits) {
    val_t v;
    v.id = bits;
    v.kind = (uint8_t)k;
    v.n = 0;
    v.c = 0;
    return v;
}

// A constant's bits as kind `to`.
static uint32_t imm_bits(const val_t* v, kind_t to) {
    uint32_t b = v->id;
    if (v->kind == to) {
        return b;
    }
    if (v->kind == K_F16) {
        b = half_to_f32(b);
    }
    if (to == K_F16) {
        return half_bits(b);
    }
    return to == K_BOOL ? b != 0 : b;
}

static uint32_t const_scalar(ctx_t* c, kind_t k, uint32_t bits) {
    const uint32_t t = type_of(c, k, 1);
    if (k == K_BOOL) {
        return decl(c, bits ? OP_CONSTANT_TRUE : OP_CONSTANT_FALSE, t, NULL, 0);
    }
    return decl(c, OP_CONSTANT, t, &bits, 1);
}

static uint32_t const_splat(ctx_t* c, kind_t k, uint32_t bits, int n) {
    const uint32_t s = const_scalar(c, k, bits);
    if (n == 1) {
        return s;
    }
    const uint32_t a[4] = {s, s, s, s};
    return decl(c, OP_CONSTANT_COMPOSITE, type_of(c, k, n), a, (size_t)n);
}

// ---- Values -----------------------------------------------------------------------------------

static uint32_t op1(ctx_t* c, uint32_t op, uint32_t type, uint32_t a) {
    const uint32_t id = new_id(c);
    EMIT(&c->body, op, type, id, a);
    return id;
}

static uint32_t op2(ctx_t* c, uint32_t op, uint32_t type, uint32_t a, uint32_t b) {
    const uint32_t id = new_id(c);
    EMIT(&c->body, op, type, id, a, b);
    return id;
}

static uint32_t op3(ctx_t* c, uint32_t op, uint32_t type, uint32_t x, uint32_t y, uint32_t z) {
    const uint32_t id = new_id(c);
    EMIT(&c->body, op, type, id, x, y, z);
    return id;
}

static uint32_t glsl1(ctx_t* c, uint32_t fn, uint32_t type, uint32_t a) {
    const uint32_t id = new_id(c);
    EMIT(&c->body, OP_EXT_INST, type, id, c->glsl, fn, a);
    return id;
}

static uint32_t convert(ctx_t* c, uint32_t id, kind_t from, kind_t to, int n) {
    if (from == to || c->bad) {
        return id;
    }
    if (to == K_BOOL) {
        return op2(c, OP_I_NOT_EQUAL, type_of(c, K_BOOL, n), convert(c, id, from, K_U32, n),
                   const_splat(c, K_U32, 0, n));
    }
    if (from == K_BOOL) {
        id = op3(c, OP_SELECT, type_of(c, K_U32, n), id, const_splat(c, K_U32, 0xFFFFFFFFu, n),
                 const_splat(c, K_U32, 0, n));
        return convert(c, id, K_U32, to, n);
    }
    if (from == K_F16) {
        return convert(c, op1(c, OP_F_CONVERT, type_of(c, K_F32, n), id), K_F32, to, n);
    }
    if (from == K_U32) {
        return convert(c, op1(c, OP_BITCAST, type_of(c, K_F32, n), id), K_F32, to, n);
    }
    return op1(c, to == K_F16 ? OP_F_CONVERT : OP_BITCAST, type_of(c, to, n), id);
}

// One component as a scalar of kind `k`.
static uint32_t scalar(ctx_t* c, const val_t* v, kind_t k) {
    if (!v->n) {
        return const_scalar(c, k, imm_bits(v, k));
    }
    uint32_t id = v->id;
    if (v->n > 1) {
        id = op2(c, OP_COMPOSITE_EXTRACT, type_of(c, (kind_t)v->kind, 1), id, v->c);
    }
    return convert(c, id, (kind_t)v->kind, k, 1);
}

// `n` components as one value of kind `k`.
static uint32_t gather(ctx_t* c, const val_t* v, kind_t k, int n) {
    if (n == 1) {
        return scalar(c, v, k);
    }
    int consts = 0, one_vec = v[0].n > 1, in_order = 1, splat = 1;
    for (int i = 0; i < n; i++) {
        consts += !v[i].n;
        one_vec = one_vec && v[i].n == v[0].n && v[i].id == v[0].id;
        in_order = in_order && v[i].c == i;
        splat = splat && v[i].n == v[0].n && v[i].id == v[0].id && v[i].c == v[0].c &&
                v[i].kind == v[0].kind;
    }
    const uint32_t t = type_of(c, k, n);
    uint32_t a[6];
    if (consts == n) {
        for (int i = 0; i < n; i++) {
            a[i] = const_scalar(c, k, imm_bits(&v[i], k));
        }
        return decl(c, OP_CONSTANT_COMPOSITE, t, a, (size_t)n);
    }
    if (one_vec && !splat) {
        uint32_t id = v[0].id;
        if (!in_order || v[0].n != n) {
            a[0] = a[1] = id;
            for (int i = 0; i < n; i++) {
                a[2 + i] = v[i].c;
            }
            id = new_id(c);
            const uint32_t head[2] = {type_of(c, (kind_t)v[0].kind, n), id};
            uint32_t all[8];
            memcpy(all, head, sizeof(head));
            memcpy(all + 2, a, (size_t)(2 + n) * sizeof(uint32_t));
            emit(c, &c->body, OP_VECTOR_SHUFFLE, all, (size_t)(4 + n));
        }
        return convert(c, id, (kind_t)v[0].kind, k, n);
    }
    uint32_t all[6];
    for (int i = 0; i < n; i++) {
        all[2 + i] = splat && i ? all[2] : scalar(c, &v[i], k);
    }
    all[0] = t;
    all[1] = new_id(c);
    emit(c, &c->body, OP_COMPOSITE_CONSTRUCT, all, (size_t)(2 + n));
    return all[1];
}

// ---- Operands ---------------------------------------------------------------------------------

typedef struct {
    int type, comps; // comps: 0, 1 or 4
    int mask;        // a destination's
    int swz[4];
    int neg, abs, half;
    int nidx;
    uint32_t idx[2];
    uint32_t bits[4]; // OPD_IMM32
} opd_t;

typedef struct {
    ctx_t* c;
    const uint32_t* w; // this instruction's words
    uint32_t n, i;
} cur_t;

static uint32_t next_word(cur_t* k) {
    if (k->i >= k->n) {
        k->c->bad = 1;
        return 0;
    }
    return k->w[k->i++];
}

static int read_opd(cur_t* k, opd_t* o) {
    ctx_t* c = k->c;
    memset(o, 0, sizeof(*o));
    const uint32_t t = next_word(k);
    const uint32_t comps = t & 3, sel = t >> 2 & 3;
    o->type = (int)(t >> 12 & 0xFF);
    o->nidx = (int)(t >> 20 & 3);
    if (comps == 3 || o->nidx > 2 || (t >> 22 & 0x1FF & ((1u << 3 * o->nidx) - 1))) {
        return fail(c); // no N-component operands, and only immediate indices
    }
    o->comps = comps == 2 ? 4 : (int)comps;
    if (o->comps == 4 && sel == 0) {
        o->mask = (int)(t >> 4 & 15);
        for (int i = 0; i < 4; i++) {
            o->swz[i] = i;
        }
    } else if (o->comps == 4 && sel == 1) {
        for (int i = 0; i < 4; i++) {
            o->swz[i] = (int)(t >> (4 + 2 * i) & 3);
        }
    } else if (o->comps == 4 && sel == 2) {
        for (int i = 0; i < 4; i++) {
            o->swz[i] = (int)(t >> 4 & 3);
        }
    } else if (o->comps == 4) {
        return fail(c);
    }
    uint32_t more = t >> 31;
    while (more && !c->bad) {
        const uint32_t e = next_word(k);
        more = e >> 31;
        if ((e & 0x3F) != 1) { // only the modifier token
            return fail(c);
        }
        o->neg = (int)(e >> 6 & 1);
        o->abs = (int)(e >> 7 & 1);
        const uint32_t prec = e >> 14 & 7;
        if ((e >> 6 & 0xFF) > 3 || prec > 2 || (e >> 17 & 0x3FFF)) {
            return fail(c); // min16int / min16uint, non-uniform indices
        }
        o->half = prec != 0;
    }
    if (o->type == OPD_IMM32) {
        if (!o->comps || o->nidx) {
            return fail(c);
        }
        for (int i = 0; i < o->comps; i++) {
            o->bits[i] = next_word(k);
        }
        if (o->comps == 4) {
            for (int i = 0; i < 4; i++) {
                o->swz[i] = i;
            }
        }
    }
    for (int i = 0; i < o->nidx; i++) {
        o->idx[i] = next_word(k);
    }
    return !c->bad;
}

static int is_const(const val_t* v, int n) {
    for (int i = 0; i < n; i++) {
        if (v[i].n) {
            return 0;
        }
    }
    return 1;
}

// A source's component for each position in `pos` (as they are stored, no modifier).
static int src_vals(ctx_t* c, const opd_t* o, const int* pos, int n, val_t* v) {
    for (int i = 0; i < n && !c->bad; i++) {
        const int s = o->swz[pos[i]];
        switch (o->type) {
        case OPD_TEMP:
            if (o->nidx != 1 || o->comps != 4 || o->idx[0] >= (uint32_t)c->ntemps) {
                return fail(c);
            }
            v[i] = c->r[o->idx[0]][s];
            break;
        case OPD_IMM32:
            v[i] = imm(K_IMM, o->bits[s]);
            break;
        case OPD_CB:
            if (o->nidx != 2 || o->comps != 4 || o->idx[0] != 0 ||
                o->idx[1] >= (uint32_t)c->cb_regs) {
                return fail(c);
            }
            v[i] = c->cb[o->idx[1]][s];
            break;
        case OPD_THREAD_ID:
        case OPD_THREAD_ID_IN_GROUP: {
            const uint32_t id = c->in_val[o->type == OPD_THREAD_ID ? 0 : 1];
            if (o->nidx || o->comps != 4 || !id) {
                return fail(c);
            }
            if (s == 3) {
                v[i] = imm(K_U32, 0);
            } else {
                v[i].id = id;
                v[i].kind = K_U32;
                v[i].n = 3;
                v[i].c = (uint8_t)s;
            }
            break;
        }
        default:
            return fail(c);
        }
    }
    return !c->bad;
}

// A source as one value of kind `k`, its modifiers applied.
static uint32_t src(ctx_t* c, const opd_t* o, const int* pos, int n, kind_t k) {
    val_t v[4];
    if (!src_vals(c, o, pos, n, v)) {
        return 0;
    }
    if ((o->abs && k != K_F32 && k != K_F16) || (o->neg && k == K_BOOL)) {
        return (uint32_t)fail(c);
    }
    uint32_t id = gather(c, v, k, n);
    const uint32_t t = type_of(c, k, n);
    if (o->abs) {
        id = glsl1(c, GLSL_F_ABS, t, id);
    }
    if (o->neg) {
        id = op1(c, k == K_U32 ? OP_S_NEGATE : OP_F_NEGATE, t, id);
    }
    return id;
}

// The kind a float instruction runs in: 16 bits if its result and all its sources but constants
// are min16float.
static kind_t float_kind(const ctx_t* c, const opd_t* dst, const opd_t* s, int ns) {
    if (!c->fp16 || (dst && !dst->half)) {
        return K_F32;
    }
    for (int i = 0; i < ns; i++) {
        if (s[i].type != OPD_IMM32 && !s[i].half) {
            return K_F32;
        }
    }
    return K_F16;
}

static int positions(int mask, int* pos) {
    int n = 0;
    for (int i = 0; i < 4; i++) {
        if (mask >> i & 1) {
            pos[n++] = i;
        }
    }
    return n;
}

static int is_dst(const ctx_t* c, const opd_t* o) {
    return o->type == OPD_TEMP && o->comps == 4 && o->nidx == 1 && !o->neg && !o->abs &&
           o->mask != 0 && o->idx[0] < (uint32_t)c->ntemps;
}

// A register is min16float or 32-bit by its last write.
static kind_t stored_kind(const ctx_t* c, const opd_t* dst, kind_t k) {
    if (dst->half && c->fp16) {
        return K_F16;
    }
    return k == K_F16 ? K_F32 : k;
}

// Writes `id`, `n` components of kind `k`, to the destination's components; n 1 goes to all.
static void write_dst(ctx_t* c, const opd_t* dst, uint32_t id, kind_t k, int n) {
    int pos[4];
    const int m = positions(dst->mask, pos);
    if (c->bad || !is_dst(c, dst) || (n != 1 && n != m)) {
        fail(c);
        return;
    }
    const kind_t to = stored_kind(c, dst, k);
    id = convert(c, id, k, to, n);
    for (int i = 0; i < m; i++) {
        val_t* v = &c->r[dst->idx[0]][pos[i]];
        v->id = id;
        v->kind = (uint8_t)to;
        v->n = (uint8_t)n;
        v->c = (uint8_t)(n > 1 ? i : 0);
    }
}

static void write_float(ctx_t* c, const opd_t* dst, uint32_t id, kind_t k, int n, int sat) {
    if (sat) {
        const uint32_t r = new_id(c);
        EMIT(&c->body, OP_EXT_INST, type_of(c, k, n), r, c->glsl, GLSL_N_CLAMP, id,
             const_splat(c, k, 0, n), const_splat(c, k, k == K_F16 ? 0x3C00u : 0x3F800000u, n));
        id = r;
    }
    write_dst(c, dst, id, k, n);
}

// ---- Declarations -----------------------------------------------------------------------------

static uint32_t new_var(ctx_t* c, uint32_t sc, uint32_t type) {
    const uint32_t p = pointer_to(c, sc, type), id = new_id(c);
    EMIT(&c->decls, OP_VARIABLE, p, id, sc);
    return id;
}

static void bind(ctx_t* c, uint32_t var, uint32_t binding) {
    EMIT(&c->deco, OP_DECORATE, var, DEC_DESCRIPTOR_SET, 0);
    EMIT(&c->deco, OP_DECORATE, var, DEC_BINDING, binding);
}

static uint32_t image_type(ctx_t* c, int storage) {
    const uint32_t a[7] = {type_of(c, K_F32, 1),
                           1, // 2D
                           0,
                           0,
                           0,
                           storage ? 2u : 1u,
                           storage ? c->storage_format : (uint32_t)FMT_UNKNOWN};
    return decl(c, OP_TYPE_IMAGE, 0, a, 7);
}

static void declaration(ctx_t* c, cur_t* k, uint32_t op, uint32_t ctl) {
    opd_t o;
    switch (op) {
    case DX_DCL_GLOBAL_FLAGS:
        return;
    case DX_DCL_TEMPS: {
        const uint32_t n = next_word(k);
        if (n > MAX_TEMPS || c->ntemps) {
            fail(c);
            return;
        }
        c->ntemps = (int)n;
        return;
    }
    case DX_DCL_THREAD_GROUP: {
        for (int i = 0; i < 3; i++) {
            c->group[i] = next_word(k);
            if (!c->group[i] || c->group[i] > 1024) {
                fail(c);
                return;
            }
        }
        if (c->group[0] * c->group[1] > 1024 || c->group[0] * c->group[1] * c->group[2] > 1024) {
            fail(c);
        }
        return;
    }
    case DX_DCL_INPUT: {
        if (!read_opd(k, &o) || (o.type != OPD_THREAD_ID && o.type != OPD_THREAD_ID_IN_GROUP)) {
            fail(c);
            return;
        }
        const int i = o.type == OPD_THREAD_ID ? 0 : 1;
        if (c->in_var[i]) {
            fail(c);
            return;
        }
        c->in_var[i] = new_var(c, SC_INPUT, type_of(c, K_U32, 3));
        c->iface[c->niface++] = c->in_var[i];
        EMIT(&c->deco, OP_DECORATE, c->in_var[i], DEC_BUILTIN,
             i ? BUILTIN_LOCAL_ID : BUILTIN_GLOBAL_ID);
        return;
    }
    case DX_DCL_CB: { // immediate indices only (ctl bit 0: dynamic)
        if (!read_opd(k, &o) || o.type != OPD_CB || o.nidx != 2 || (ctl & 1) || c->cb_regs ||
            o.idx[0] != 0 || !o.idx[1] || o.idx[1] > MAX_CB_REGS) {
            fail(c);
            return;
        }
        c->cb_regs = (int)o.idx[1];
        const uint32_t arr[2] = {type_of(c, K_F32, 4), u32_const(c, o.idx[1])};
        const uint32_t t = decl(c, OP_TYPE_ARRAY, 0, arr, 2);
        const uint32_t s = decl(c, OP_TYPE_STRUCT, 0, &t, 1);
        EMIT(&c->deco, OP_DECORATE, t, DEC_ARRAY_STRIDE, 16);
        EMIT(&c->deco, OP_MEMBER_DECORATE, s, 0, DEC_OFFSET, 0);
        EMIT(&c->deco, OP_DECORATE, s, DEC_BLOCK);
        c->cb_var = new_var(c, SC_UNIFORM, s);
        bind(c, c->cb_var, 0);
        return;
    }
    case DX_DCL_SAMPLER:
        // in order from 0, as lsfg_chain.c binds them (the same for textures and UAVs)
        if (!read_opd(k, &o) || o.type != OPD_SAMPLER || o.nidx != 1 || (ctl & 15) ||
            c->nsamplers >= MAX_SAMPLERS || o.idx[0] != (uint32_t)c->nsamplers) {
            fail(c);
            return;
        }
        c->sampler[c->nsamplers] =
            new_var(c, SC_UNIFORM_CONSTANT, decl(c, OP_TYPE_SAMPLER, 0, NULL, 0));
        bind(c, c->sampler[c->nsamplers], 16u + (uint32_t)c->nsamplers);
        c->nsamplers++;
        return;
    case DX_DCL_RESOURCE:
    case DX_DCL_UAV_TYPED: {
        const int uav = op == DX_DCL_UAV_TYPED;
        int* n = uav ? &c->nuavs : &c->ntextures;
        if (!read_opd(k, &o) || o.type != (uav ? OPD_UAV : OPD_RESOURCE) || o.nidx != 1 ||
            (ctl & 31) != DIM_TEXTURE2D || *n >= (uav ? MAX_UAVS : MAX_TEXTURES) ||
            o.idx[0] != (uint32_t)*n || next_word(k) != 0x5555u) { // float in all four
            fail(c);
            return;
        }
        const uint32_t var = new_var(c, SC_UNIFORM_CONSTANT, image_type(c, uav));
        bind(c, var, (uav ? 48u : 32u) + (uint32_t)*n);
        if (uav) {
            EMIT(&c->deco, OP_DECORATE, var, DEC_NON_READABLE);
        }
        (uav ? c->uav : c->texture)[(*n)++] = var;
        return;
    }
    case DX_DCL_TGSM_STRUCTURED: {
        if (!read_opd(k, &o) || o.type != OPD_TGSM || o.nidx != 1 || o.idx[0] != 0 || c->tgsm) {
            fail(c);
            return;
        }
        const uint32_t stride = next_word(k), count = next_word(k);
        if (!stride || (stride & 3) || stride > 2048 || !count || count > 32768u / stride) {
            fail(c);
            return;
        }
        c->tgsm_words = stride / 4;
        c->tgsm_count = count;
        uint32_t a[2] = {type_of(c, K_U32, 1), u32_const(c, c->tgsm_words)};
        a[0] = decl(c, OP_TYPE_ARRAY, 0, a, 2);
        a[1] = u32_const(c, count);
        c->tgsm = new_var(c, SC_WORKGROUP, decl(c, OP_TYPE_ARRAY, 0, a, 2));
        return;
    }
    default:
        fail(c);
        return;
    }
}

// The start of main: the inputs and the constant buffer are read once.
static int begin_main(ctx_t* c) {
    c->r = (val_t(*)[4])calloc((size_t)(c->ntemps ? c->ntemps : 1), sizeof(*c->r)); // all K_IMM 0
    if (!c->r || !c->group[0]) {
        return fail(c);
    }
    c->block = new_id(c);
    EMIT(&c->body, OP_LABEL, c->block);
    for (int i = 0; i < 2; i++) {
        if (c->in_var[i]) {
            c->in_val[i] = op1(c, OP_LOAD, type_of(c, K_U32, 3), c->in_var[i]);
        }
    }
    for (int i = 0; i < c->cb_regs; i++) {
        const uint32_t t = type_of(c, K_F32, 4);
        const uint32_t p = op3(c, OP_ACCESS_CHAIN, pointer_to(c, SC_UNIFORM, t), c->cb_var,
                               u32_const(c, 0), u32_const(c, (uint32_t)i));
        const uint32_t v = op1(c, OP_LOAD, t, p);
        for (int j = 0; j < 4; j++) {
            c->cb[i][j].id = v;
            c->cb[i][j].kind = K_F32;
            c->cb[i][j].n = 4;
            c->cb[i][j].c = (uint8_t)j;
        }
    }
    return !c->bad;
}

// ---- if / else / endif ------------------------------------------------------------------------

static void begin_if(ctx_t* c, uint32_t cond, int nonzero) {
    if (c->bad || c->nifs >= MAX_IF) {
        fail(c);
        return;
    }
    if_t* f = &c->ifs[c->nifs];
    memset(f, 0, sizeof(*f));
    f->saved = (val_t(*)[4])malloc((size_t)c->ntemps * sizeof(*c->r) + 1);
    if (!f->saved) {
        fail(c);
        return;
    }
    c->nifs++;
    memcpy(f->saved, c->r, (size_t)c->ntemps * sizeof(*c->r));
    const uint32_t then_label = new_id(c);
    f->else_label = new_id(c);
    f->merge_label = new_id(c);
    EMIT(&c->body, OP_SELECTION_MERGE, f->merge_label, 0);
    EMIT(&c->body, OP_BRANCH_CONDITIONAL, cond, nonzero ? then_label : f->else_label,
         nonzero ? f->else_label : then_label);
    EMIT(&c->body, OP_LABEL, then_label);
    c->block = then_label;
}

static void begin_else(ctx_t* c) {
    if (c->bad || !c->nifs || c->ifs[c->nifs - 1].in_else) {
        fail(c);
        return;
    }
    if_t* f = &c->ifs[c->nifs - 1];
    f->in_else = 1;
    f->then_end = c->body.n; // its branch is written at the endif, after what the phis need
    f->then_label = c->block;
    for (int i = 0; i < c->ntemps; i++) {
        for (int j = 0; j < 4; j++) {
            const val_t v = c->r[i][j];
            c->r[i][j] = f->saved[i][j];
            f->saved[i][j] = v;
        }
    }
    EMIT(&c->body, OP_LABEL, f->else_label);
    c->block = f->else_label;
}

static kind_t joined_kind(const val_t* a, const val_t* b) {
    if (a->kind == b->kind) {
        return a->kind == K_IMM ? K_U32 : (kind_t)a->kind;
    }
    if (a->kind == K_IMM && b->kind != K_BOOL) {
        return (kind_t)b->kind;
    }
    if (b->kind == K_IMM && a->kind != K_BOOL) {
        return (kind_t)a->kind;
    }
    const int floats = (a->kind == K_F32 || a->kind == K_F16) && (b->kind == K_F32 || b->kind == K_F16);
    return floats ? K_F32 : K_U32;
}

static void end_if(ctx_t* c) {
    if (!c->bad && c->nifs && !c->ifs[c->nifs - 1].in_else) {
        begin_else(c);
    }
    if (c->bad || !c->nifs) {
        fail(c);
        return;
    }
    if_t* f = &c->ifs[c->nifs - 1];
    buf_t phis = {0}, then_part = {0};
    for (int i = 0; i < c->ntemps && !c->bad; i++) {
        for (int j = 0; j < 4; j++) {
            const val_t t = f->saved[i][j];
            val_t* e = &c->r[i][j];
            if (t.id == e->id && t.kind == e->kind && t.n == e->n && t.c == e->c) {
                continue;
            }
            const kind_t k = joined_kind(&t, e);
            const uint32_t else_id = scalar(c, e, k);
            // the then branch's side goes at that branch's end
            const buf_t body = c->body;
            c->body = then_part;
            const uint32_t then_id = scalar(c, &t, k);
            then_part = c->body;
            c->body = body;
            const uint32_t id = new_id(c);
            EMIT(&phis, OP_PHI, type_of(c, k, 1), id, then_id, f->then_label, else_id, c->block);
            e->id = id;
            e->kind = (uint8_t)k;
            e->n = 1;
            e->c = 0;
        }
    }
    EMIT(&then_part, OP_BRANCH, f->merge_label);
    EMIT(&c->body, OP_BRANCH, f->merge_label);
    EMIT(&c->body, OP_LABEL, f->merge_label);
    if (buf_room(c, &c->body, then_part.n + phis.n)) {
        uint32_t* w = c->body.w;
        memmove(w + f->then_end + then_part.n, w + f->then_end,
                (c->body.n - f->then_end) * sizeof(uint32_t));
        memcpy(w + f->then_end, then_part.w, then_part.n * sizeof(uint32_t));
        c->body.n += then_part.n;
        if (phis.n) {
            memcpy(w + c->body.n, phis.w, phis.n * sizeof(uint32_t));
            c->body.n += phis.n;
        }
    }
    free(phis.w);
    free(then_part.w);
    c->block = f->merge_label;
    free(f->saved);
    f->saved = NULL;
    c->nifs--;
}

// ---- Instructions -----------------------------------------------------------------------------

static const int kXYZW[4] = {0, 1, 2, 3};

static void mov(ctx_t* c, const opd_t* dst, const opd_t* s, int sat) {
    int pos[4];
    const int n = positions(dst->mask, pos);
    val_t v[4];
    if (!is_dst(c, dst)) {
        fail(c);
        return;
    }
    if (s->neg || s->abs || sat) {
        const kind_t k = float_kind(c, dst, s, 1);
        write_float(c, dst, src(c, s, pos, n, k), k, n, sat);
        return;
    }
    if (!src_vals(c, s, pos, n, v)) {
        return;
    }
    // Constants and 32-bit values are kept as they are: no code.
    const int half = dst->half && c->fp16;
    int keep = 1;
    for (int i = 0; i < n; i++) {
        keep = keep && (!v[i].n || (v[i].kind == K_F16) == half);
    }
    if (keep) {
        for (int i = 0; i < n; i++) {
            const kind_t k = stored_kind(c, dst, (kind_t)v[i].kind);
            if (!v[i].n) {
                v[i] = imm(k, imm_bits(&v[i], k));
            }
            c->r[dst->idx[0]][pos[i]] = v[i];
        }
        return;
    }
    const kind_t k = half ? K_F16 : K_F32;
    write_dst(c, dst, gather(c, v, k, n), k, n);
}

static void movc(ctx_t* c, const opd_t* dst, const opd_t* s, int sat) {
    int pos[4];
    const int n = positions(dst->mask, pos);
    val_t v[8];
    if (!src_vals(c, &s[1], pos, n, v) || !src_vals(c, &s[2], pos, n, v + n)) {
        return;
    }
    kind_t k = float_kind(c, dst, s + 1, 2);
    if (k == K_F32 && !dst->half && !sat && !s[1].neg && !s[1].abs && !s[2].neg && !s[2].abs) {
        for (int i = 0; i < 2 * n; i++) { // its bits, unless it is all floats
            if (v[i].kind != K_F32 && v[i].kind != K_F16) {
                k = K_U32;
            }
        }
    }
    const uint32_t cond = src(c, &s[0], pos, n, K_BOOL);
    const uint32_t a = src(c, &s[1], pos, n, k), b = src(c, &s[2], pos, n, k);
    const uint32_t id = op3(c, OP_SELECT, type_of(c, k, n), cond, a, b);
    if (k == K_U32) {
        write_dst(c, dst, id, k, n);
    } else {
        write_float(c, dst, id, k, n, sat);
    }
}

static void float_op(ctx_t* c, uint32_t op, const opd_t* dst, const opd_t* s, int ns, int sat) {
    int pos[4];
    const int n = positions(dst->mask, pos);
    const kind_t k = float_kind(c, dst, s, ns);
    if (op == DX_DP3 || op == DX_DP4) {
        const int m = op == DX_DP4 ? 4 : 3;
        const uint32_t a = src(c, &s[0], kXYZW, m, k), b = src(c, &s[1], kXYZW, m, k);
        write_float(c, dst, op2(c, OP_DOT, type_of(c, k, 1), a, b), k, 1, sat);
        return;
    }
    uint32_t v[3] = {0, 0, 0};
    for (int i = 0; i < ns; i++) {
        v[i] = src(c, &s[i], pos, n, k);
    }
    const uint32_t t = type_of(c, k, n);
    uint32_t id = 0;
    switch (op) {
    case DX_ADD:
        id = op2(c, OP_F_ADD, t, v[0], v[1]);
        break;
    case DX_MUL:
        id = op2(c, OP_F_MUL, t, v[0], v[1]);
        break;
    case DX_DIV:
        id = op2(c, OP_F_DIV, t, v[0], v[1]);
        break;
    case DX_MAD:
        id = op2(c, OP_F_ADD, t, op2(c, OP_F_MUL, t, v[0], v[1]), v[2]);
        break;
    case DX_MIN: // the operand that is a number, as in Direct3D
    case DX_MAX:
        id = new_id(c);
        EMIT(&c->body, OP_EXT_INST, t, id, c->glsl, op == DX_MIN ? GLSL_N_MIN : GLSL_N_MAX, v[0],
             v[1]);
        break;
    case DX_EXP:
        id = glsl1(c, GLSL_EXP2, t, v[0]);
        break;
    default: // DX_LOG
        id = glsl1(c, GLSL_LOG2, t, v[0]);
        break;
    }
    write_float(c, dst, id, k, n, sat);
}

static void compare(ctx_t* c, uint32_t op, const opd_t* dst, const opd_t* s) {
    int pos[4];
    const int n = positions(dst->mask, pos);
    const kind_t k = op == DX_GE ? float_kind(c, NULL, s, 2) : K_U32;
    if (dst->half) {
        fail(c);
        return;
    }
    const uint32_t a = src(c, &s[0], pos, n, k), b = src(c, &s[1], pos, n, k);
    const uint32_t f = op == DX_GE    ? OP_F_ORD_GREATER_EQUAL
                       : op == DX_IEQ ? OP_I_EQUAL
                                      : OP_I_NOT_EQUAL;
    write_dst(c, dst, op2(c, f, type_of(c, K_BOOL, n), a, b), K_BOOL, n);
}

static void bit_and(ctx_t* c, const opd_t* dst, const opd_t* s) {
    int pos[4];
    const int n = positions(dst->mask, pos);
    val_t v[2][4];
    if (!src_vals(c, &s[0], pos, n, v[0]) || !src_vals(c, &s[1], pos, n, v[1])) {
        return;
    }
    int bools = 1;
    for (int i = 0; i < n; i++) {
        bools = bools && v[0][i].kind == K_BOOL && v[1][i].kind == K_BOOL;
    }
    const kind_t k = bools ? K_BOOL : K_U32;
    if (s[0].neg || s[1].neg) {
        fail(c);
        return;
    }
    const uint32_t a = src(c, &s[0], pos, n, k), b = src(c, &s[1], pos, n, k);
    write_dst(c, dst, op2(c, bools ? OP_LOGICAL_AND : OP_BITWISE_AND, type_of(c, k, n), a, b), k,
              n);
}

static void int_op(ctx_t* c, uint32_t op, const opd_t* dst, const opd_t* s, int ns) {
    int pos[4];
    const int n = positions(dst->mask, pos);
    const uint32_t t = type_of(c, K_U32, n);
    if (dst->half) {
        fail(c);
        return;
    }
    uint32_t v[3] = {0, 0, 0};
    for (int i = 0; i < ns; i++) {
        val_t sh[4];
        if (i == 1 && (op == DX_ISHL || op == DX_USHR)) { // the low 5 bits count
            if (s[1].neg || s[1].abs || !src_vals(c, &s[1], pos, n, sh)) {
                fail(c);
                return;
            }
            if (is_const(sh, n)) {
                for (int j = 0; j < n; j++) {
                    sh[j] = imm(K_U32, imm_bits(&sh[j], K_U32) & 31);
                }
                v[i] = gather(c, sh, K_U32, n);
            } else {
                v[i] = op2(c, OP_BITWISE_AND, t, gather(c, sh, K_U32, n),
                           const_splat(c, K_U32, 31, n));
            }
            continue;
        }
        v[i] = src(c, &s[i], pos, n, K_U32);
    }
    uint32_t id = 0;
    switch (op) {
    case DX_IADD:
        id = op2(c, OP_I_ADD, t, v[0], v[1]);
        break;
    case DX_IMUL:
        id = op2(c, OP_I_MUL, t, v[0], v[1]);
        break;
    case DX_IMAD:
        id = op2(c, OP_I_ADD, t, op2(c, OP_I_MUL, t, v[0], v[1]), v[2]);
        break;
    case DX_ISHL:
        id = op2(c, OP_SHIFT_LEFT_LOGICAL, t, v[0], v[1]);
        break;
    default: // DX_USHR
        id = op2(c, OP_SHIFT_RIGHT_LOGICAL, t, v[0], v[1]);
        break;
    }
    write_dst(c, dst, id, K_U32, n);
}

// quotient and remainder; by zero gives all ones, as in Direct3D (undefined in SPIR-V)
static void udiv(ctx_t* c, const opd_t* q, const opd_t* r, const opd_t* s) {
    uint32_t out[2] = {0, 0};
    int count[2] = {0, 0};
    for (int i = 0; i < 2 && !c->bad; i++) { // both are read before either is written
        const opd_t* d = i ? r : q;
        int pos[4];
        if (d->type == OPD_NULL) {
            continue;
        }
        if (!is_dst(c, d) || d->half) {
            fail(c);
            return;
        }
        const int n = count[i] = positions(d->mask, pos);
        const uint32_t t = type_of(c, K_U32, n), tb = type_of(c, K_BOOL, n);
        const uint32_t a = src(c, &s[0], pos, n, K_U32), b = src(c, &s[1], pos, n, K_U32);
        const uint32_t zero = op2(c, OP_I_EQUAL, tb, b, const_splat(c, K_U32, 0, n));
        const uint32_t safe = op3(c, OP_SELECT, t, zero, const_splat(c, K_U32, 1, n), b);
        const uint32_t v = op2(c, i ? OP_U_MOD : OP_U_DIV, t, a, safe);
        out[i] = op3(c, OP_SELECT, t, zero, const_splat(c, K_U32, 0xFFFFFFFFu, n), v);
    }
    for (int i = 0; i < 2 && !c->bad; i++) {
        if (count[i]) {
            write_dst(c, i ? r : q, out[i], K_U32, count[i]);
        }
    }
}

static void int_to_float(ctx_t* c, int is_signed, const opd_t* dst, const opd_t* s) {
    int pos[4];
    const int n = positions(dst->mask, pos);
    val_t v[4];
    if (!is_dst(c, dst) || !src_vals(c, s, pos, n, v)) {
        fail(c);
        return;
    }
    if (is_const(v, n) && !s->neg && !s->abs) {
        for (int i = 0; i < n; i++) {
            const uint32_t u = imm_bits(&v[i], K_U32);
            const float f = is_signed ? (float)(int32_t)u : (float)u;
            const kind_t k = stored_kind(c, dst, K_F32);
            const val_t f32 = imm(K_F32, f2u(f));
            c->r[dst->idx[0]][pos[i]] = imm(k, imm_bits(&f32, k));
        }
        return;
    }
    const uint32_t u = src(c, s, pos, n, K_U32);
    write_dst(c, dst,
              op1(c, is_signed ? OP_CONVERT_S_TO_F : OP_CONVERT_U_TO_F, type_of(c, K_F32, n), u),
              K_F32, n);
}

// A texture result (`v`, a 32-bit float vec4) through the resource's swizzle into dst.
static void write_texel(ctx_t* c, const opd_t* dst, const opd_t* tex, const val_t* v) {
    int pos[4];
    val_t o[4];
    const int n = positions(dst->mask, pos);
    if (c->bad || !is_dst(c, dst) || tex->comps != 4) {
        fail(c);
        return;
    }
    for (int i = 0; i < n; i++) {
        o[i] = v[tex->swz[pos[i]]];
    }
    const kind_t k = stored_kind(c, dst, K_F32);
    write_dst(c, dst, gather(c, o, k, n), k, n);
}

static void sample_l(ctx_t* c, const opd_t* o, const int* offset) {
    const opd_t *dst = &o[0], *tex = &o[2], *smp = &o[3];
    if (tex->type != OPD_RESOURCE || tex->nidx != 1 || tex->idx[0] >= (uint32_t)c->ntextures ||
        smp->type != OPD_SAMPLER || smp->nidx != 1 || smp->idx[0] >= (uint32_t)c->nsamplers) {
        fail(c);
        return;
    }
    const uint32_t ti = image_type(c, 0);
    const uint32_t at = src(c, &o[1], kXYZW, 2, K_F32), lod = src(c, &o[4], kXYZW, 1, K_F32);
    const uint32_t image = op1(c, OP_LOAD, ti, c->texture[tex->idx[0]]);
    const uint32_t sampler =
        op1(c, OP_LOAD, decl(c, OP_TYPE_SAMPLER, 0, NULL, 0), c->sampler[smp->idx[0]]);
    const uint32_t both = op2(c, OP_SAMPLED_IMAGE, decl(c, OP_TYPE_SAMPLED_IMAGE, 0, &ti, 1),
                              image, sampler);
    const uint32_t id = new_id(c), t = type_of(c, K_F32, 4);
    if (offset[0] || offset[1]) {
        const uint32_t ty = type_int32(c);
        const uint32_t bits[2] = {(uint32_t)offset[0], (uint32_t)offset[1]};
        const uint32_t xy[2] = {decl(c, OP_CONSTANT, ty, &bits[0], 1),
                                decl(c, OP_CONSTANT, ty, &bits[1], 1)};
        const uint32_t v2[2] = {ty, 2};
        const uint32_t ofs =
            decl(c, OP_CONSTANT_COMPOSITE, decl(c, OP_TYPE_VECTOR, 0, v2, 2), xy, 2);
        EMIT(&c->body, OP_IMAGE_SAMPLE_EXPLICIT_LOD, t, id, both, at, 2u | 8u, lod, ofs);
    } else {
        EMIT(&c->body, OP_IMAGE_SAMPLE_EXPLICIT_LOD, t, id, both, at, 2u, lod);
    }
    val_t v[4];
    for (int i = 0; i < 4; i++) {
        v[i].id = id;
        v[i].kind = K_F32;
        v[i].n = 4;
        v[i].c = (uint8_t)i;
    }
    write_texel(c, dst, tex, v);
}

// width, height, 0, mips as floats
static void resinfo(ctx_t* c, const opd_t* o) {
    const opd_t *dst = &o[0], *tex = &o[2];
    if (tex->type != OPD_RESOURCE || tex->nidx != 1 || tex->comps != 4 ||
        tex->idx[0] >= (uint32_t)c->ntextures) {
        fail(c);
        return;
    }
    const uint32_t lod = src(c, &o[1], kXYZW, 1, K_U32);
    const uint32_t image = op1(c, OP_LOAD, image_type(c, 0), c->texture[tex->idx[0]]);
    const uint32_t size = op2(c, OP_IMAGE_QUERY_SIZE_LOD, type_of(c, K_U32, 2), image, lod);
    val_t v[4];
    memset(v, 0, sizeof(v)); // z: K_IMM 0
    v[0].id = op1(c, OP_CONVERT_U_TO_F, type_of(c, K_F32, 2), size);
    v[0].kind = K_F32;
    v[0].n = 2;
    v[1] = v[0];
    v[1].c = 1;
    for (int i = 0; i < 4; i++) {
        if ((dst->mask >> i & 1) && tex->swz[i] == 3 && !v[3].n) {
            const uint32_t levels = op1(c, OP_IMAGE_QUERY_LEVELS, type_of(c, K_U32, 1), image);
            v[3].id = op1(c, OP_CONVERT_U_TO_F, type_of(c, K_F32, 1), levels);
            v[3].kind = K_F32;
            v[3].n = 1;
        }
    }
    c->queries = 1;
    write_texel(c, dst, tex, v);
}

static void store_uav(ctx_t* c, const opd_t* o) {
    if (o[0].type != OPD_UAV || o[0].nidx != 1 || o[0].mask != 15 ||
        o[0].idx[0] >= (uint32_t)c->nuavs) {
        fail(c);
        return;
    }
    const uint32_t at = src(c, &o[1], kXYZW, 2, K_U32), v = src(c, &o[2], kXYZW, 4, K_F32);
    const uint32_t image = op1(c, OP_LOAD, image_type(c, 1), c->uav[o[0].idx[0]]);
    EMIT(&c->body, OP_IMAGE_WRITE, image, at, v);
}

// A pointer to word `word` past the byte offset of groupshared structure `index`.
static uint32_t tgsm_ptr(ctx_t* c, uint32_t index, const opd_t* offset, int word) {
    val_t v;
    if (offset->neg || offset->abs || !src_vals(c, offset, kXYZW, 1, &v)) {
        return (uint32_t)fail(c);
    }
    uint32_t at;
    if (!v.n) {
        const uint32_t i = imm_bits(&v, K_U32) / 4 + (uint32_t)word;
        if (i >= c->tgsm_words) {
            return (uint32_t)fail(c);
        }
        at = u32_const(c, i);
    } else {
        const uint32_t t = type_of(c, K_U32, 1);
        at = op2(c, OP_SHIFT_RIGHT_LOGICAL, t, scalar(c, &v, K_U32), u32_const(c, 2));
        if (word) {
            at = op2(c, OP_I_ADD, t, at, u32_const(c, (uint32_t)word));
        }
    }
    return op3(c, OP_ACCESS_CHAIN, pointer_to(c, SC_WORKGROUP, type_of(c, K_U32, 1)), c->tgsm,
               index, at);
}

static void ld_structured(ctx_t* c, const opd_t* o) {
    const opd_t *dst = &o[0], *mem = &o[3];
    int pos[4];
    val_t v[4];
    const int n = positions(dst->mask, pos);
    if (!is_dst(c, dst) || mem->type != OPD_TGSM || mem->comps != 4 || mem->nidx != 1 ||
        mem->idx[0] != 0 || !c->tgsm) {
        fail(c);
        return;
    }
    const uint32_t index = src(c, &o[1], kXYZW, 1, K_U32);
    for (int i = 0; i < n && !c->bad; i++) {
        const uint32_t p = tgsm_ptr(c, index, &o[2], mem->swz[pos[i]]);
        v[i].id = op1(c, OP_LOAD, type_of(c, K_U32, 1), p);
        v[i].kind = K_U32;
        v[i].n = 1;
        v[i].c = 0;
    }
    if (!c->bad) {
        const kind_t k = stored_kind(c, dst, K_U32);
        write_dst(c, dst, gather(c, v, k, n), k, n);
    }
}

static void store_structured(ctx_t* c, const opd_t* o) {
    int pos[4];
    const int n = positions(o[0].mask, pos);
    if (o[0].type != OPD_TGSM || o[0].comps != 4 || o[0].nidx != 1 || o[0].idx[0] != 0 || !n ||
        !c->tgsm) {
        fail(c);
        return;
    }
    const uint32_t index = src(c, &o[1], kXYZW, 1, K_U32);
    for (int i = 0; i < n && !c->bad; i++) {
        const uint32_t v = src(c, &o[3], &pos[i], 1, K_U32);
        const uint32_t p = tgsm_ptr(c, index, &o[2], pos[i]);
        EMIT(&c->body, OP_STORE, p, v);
    }
}

// How many operands an instruction has; -1: not one of ours.
static int operand_count(uint32_t op) {
    switch (op) {
    case DX_ELSE:
    case DX_ENDIF:
    case DX_RET:
    case DX_SYNC:
        return 0;
    case DX_IF:
        return 1;
    case DX_EXP:
    case DX_LOG:
    case DX_MOV:
    case DX_ITOF:
    case DX_UTOF:
        return 2;
    case DX_ADD:
    case DX_AND:
    case DX_DIV:
    case DX_DP3:
    case DX_DP4:
    case DX_GE:
    case DX_IADD:
    case DX_IEQ:
    case DX_INE:
    case DX_ISHL:
    case DX_USHR:
    case DX_MIN:
    case DX_MAX:
    case DX_MUL:
    case DX_RESINFO:
    case DX_STORE_UAV_TYPED:
        return 3;
    case DX_IMAD:
    case DX_IMUL:
    case DX_MAD:
    case DX_MOVC:
    case DX_UDIV:
    case DX_LD_STRUCTURED:
    case DX_STORE_STRUCTURED:
        return 4;
    case DX_SAMPLE_L:
        return 5;
    default:
        return -1;
    }
}

static int sign4(uint32_t v) {
    return (int)(v & 7) - (int)(v & 8);
}

// One instruction. Returns 1 at the shader's last ret.
static int instruction(ctx_t* c, cur_t* k, uint32_t op, uint32_t ctl) {
    int offset[2] = {0, 0};
    uint32_t more = k->w[0] >> 31;
    while (more && !c->bad) { // the texture's kind and type are the declaration's: only offsets
        const uint32_t e = next_word(k);
        more = e >> 31;
        if ((e & 0x3F) == 1) {
            offset[0] = sign4(e >> 9);
            offset[1] = sign4(e >> 13);
        } else if ((e & 0x3F) != 2 && (e & 0x3F) != 3) {
            return !fail(c);
        }
    }
    const int n = operand_count(op);
    opd_t o[5];
    if (n < 0) {
        return !fail(c);
    }
    for (int i = 0; i < n; i++) {
        if (!read_opd(k, &o[i])) {
            return 1;
        }
    }
    if (k->i != k->n) {
        return !fail(c);
    }
    const int sat = (int)(ctl >> 2 & 1);
    switch (op) {
    case DX_RET:
        if (c->nifs) {
            fail(c); // an early return
        }
        emit(c, &c->body, OP_RETURN, NULL, 0);
        return 1;
    case DX_IF: {
        const uint32_t cond = src(c, &o[0], kXYZW, 1, K_BOOL);
        begin_if(c, cond, (int)(ctl >> 7 & 1));
        break;
    }
    case DX_ELSE:
        begin_else(c);
        break;
    case DX_ENDIF:
        end_if(c);
        break;
    case DX_SYNC: { // GroupMemoryBarrierWithGroupSync
        const uint32_t wg = u32_const(c, 2);
        if ((ctl & 15) != 3) {
            fail(c);
            break;
        }
        EMIT(&c->body, OP_CONTROL_BARRIER, wg, wg, u32_const(c, 0x108)); // acquire-release
        break;
    }
    case DX_MOV:
        mov(c, &o[0], &o[1], sat);
        break;
    case DX_MOVC:
        movc(c, &o[0], &o[1], sat);
        break;
    case DX_ADD:
    case DX_MUL:
    case DX_DIV:
    case DX_MAD:
    case DX_MIN:
    case DX_MAX:
    case DX_EXP:
    case DX_LOG:
    case DX_DP3:
    case DX_DP4:
        float_op(c, op, &o[0], &o[1], n - 1, sat);
        break;
    case DX_GE:
    case DX_IEQ:
    case DX_INE:
        compare(c, op, &o[0], &o[1]);
        break;
    case DX_AND:
        bit_and(c, &o[0], &o[1]);
        break;
    case DX_IADD:
    case DX_IMAD:
    case DX_ISHL:
    case DX_USHR:
        int_op(c, op, &o[0], &o[1], n - 1);
        break;
    case DX_IMUL: // the high half isn't used
        if (o[0].type != OPD_NULL) {
            fail(c);
            break;
        }
        int_op(c, op, &o[1], &o[2], 2);
        break;
    case DX_UDIV:
        udiv(c, &o[0], &o[1], &o[2]);
        break;
    case DX_ITOF:
    case DX_UTOF:
        int_to_float(c, op == DX_ITOF, &o[0], &o[1]);
        break;
    case DX_SAMPLE_L:
        sample_l(c, o, offset);
        break;
    case DX_RESINFO:
        if (ctl & 3) { // floats
            fail(c);
            break;
        }
        resinfo(c, o);
        break;
    case DX_STORE_UAV_TYPED:
        store_uav(c, o);
        break;
    case DX_LD_STRUCTURED:
        ld_structured(c, o);
        break;
    case DX_STORE_STRUCTURED:
        store_structured(c, o);
        break;
    default:
        fail(c);
        break;
    }
    return 0;
}

static int is_declaration(uint32_t op) {
    return op == DX_DCL_RESOURCE || op == DX_DCL_CB || op == DX_DCL_SAMPLER ||
           op == DX_DCL_INPUT || op == DX_DCL_TEMPS || op == DX_DCL_GLOBAL_FLAGS ||
           op == DX_DCL_THREAD_GROUP || op == DX_DCL_UAV_TYPED || op == DX_DCL_TGSM_STRUCTURED;
}

static int translate(ctx_t* c) {
    size_t at = 2;
    int in_main = 0, done = 0;
    while (at < c->nw && !done) {
        cur_t k;
        const uint32_t t = c->w[at];
        k.c = c;
        k.w = c->w + at;
        k.n = t >> 24 & 0x7F;
        k.i = 1;
        if (!k.n || k.n > c->nw - at) {
            return fail(c);
        }
        const uint32_t op = t & 0x7FF, ctl = t >> 11 & 0x1FFF;
        if (is_declaration(op)) {
            if (in_main) {
                return fail(c);
            }
            declaration(c, &k, op, ctl);
            if (k.i != k.n) {
                return fail(c);
            }
        } else {
            if (!in_main && !begin_main(c)) {
                return 0;
            }
            in_main = 1;
            done = instruction(c, &k, op, ctl);
        }
        if (c->bad) {
            return 0;
        }
        at += k.n;
    }
    return done && at == c->nw ? 1 : fail(c);
}

// ---- The module -------------------------------------------------------------------------------

static uint32_t* finish(ctx_t* c, uint32_t* nwords) {
    buf_t m = {0};
    const uint32_t fn = new_id(c), t_void = decl(c, OP_TYPE_VOID, 0, NULL, 0);
    const uint32_t t_fn = decl(c, OP_TYPE_FUNCTION, 0, &t_void, 1);
    const uint32_t head[5] = {0x07230203u, 0x00010000u, 0, c->next_id, 0};
    if (!buf_room(c, &m, 5)) {
        return NULL;
    }
    memcpy(m.w, head, sizeof(head));
    m.n = 5;
    EMIT(&m, OP_CAPABILITY, 1); // Shader
    if (c->fp16) {
        EMIT(&m, OP_CAPABILITY, 9); // Float16
    }
    if (c->storage_format == FMT_R8) {
        EMIT(&m, OP_CAPABILITY, 49); // StorageImageExtendedFormats
    }
    if (c->storage_format == FMT_UNKNOWN) {
        EMIT(&m, OP_CAPABILITY, 56); // StorageImageWriteWithoutFormat
    }
    if (c->queries) {
        EMIT(&m, OP_CAPABILITY, 50); // ImageQuery
    }
    // "GLSL.std.450", "main"
    EMIT(&m, OP_EXT_INST_IMPORT, c->glsl, 0x4C534C47u, 0x6474732Eu, 0x3035342Eu, 0);
    EMIT(&m, OP_MEMORY_MODEL, 0, 1);
    uint32_t e[6] = {5, fn, 0x6E69616Du, 0, 0, 0};
    memcpy(e + 4, c->iface, (size_t)c->niface * sizeof(uint32_t));
    emit(c, &m, OP_ENTRY_POINT, e, 4 + (size_t)c->niface);
    EMIT(&m, OP_EXECUTION_MODE, fn, 17, c->group[0], c->group[1], c->group[2]);
    if (buf_room(c, &m, c->deco.n + c->decls.n + c->body.n + 6)) {
        const buf_t* parts[2] = {&c->deco, &c->decls};
        for (int i = 0; i < 2; i++) {
            if (parts[i]->n) {
                memcpy(m.w + m.n, parts[i]->w, parts[i]->n * sizeof(uint32_t));
                m.n += parts[i]->n;
            }
        }
        EMIT(&m, OP_FUNCTION, t_void, fn, 0, t_fn);
        memcpy(m.w + m.n, c->body.w, c->body.n * sizeof(uint32_t));
        m.n += c->body.n;
        emit(c, &m, OP_FUNCTION_END, NULL, 0);
    }
    if (c->bad) {
        free(m.w);
        return NULL;
    }
    *nwords = (uint32_t)m.n;
    return m.w;
}

static uint32_t rd32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int lsfg_dxbc_is(const uint8_t* p, size_t n) {
    return n >= 32 && !memcmp(p, "DXBC", 4);
}

// The SHEX chunk's words, or NULL.
static uint32_t* read_shex(const uint8_t* p, size_t n, size_t* nw) {
    if (!lsfg_dxbc_is(p, n)) {
        return NULL;
    }
    const uint32_t size = rd32(p + 24), chunks = rd32(p + 28);
    if (size > n || chunks > MAX_CHUNKS || size < 32 + 4 * (size_t)chunks) {
        return NULL;
    }
    for (uint32_t i = 0; i < chunks; i++) {
        const uint32_t at = rd32(p + 32 + 4 * (size_t)i);
        if (at > size || size - at < 8) {
            return NULL;
        }
        const uint32_t len = rd32(p + at + 4);
        if (len > size - at - 8) {
            return NULL;
        }
        if (memcmp(p + at, "SHEX", 4) != 0) {
            continue;
        }
        const uint8_t* s = p + at + 8;
        if (len < 8 || len > MAX_SHEX_BYTES || rd32(s) >> 16 != 5 || (rd32(s) >> 4 & 15) != 5 ||
            rd32(s + 4) > len / 4 || rd32(s + 4) < 2) { // cs_5_x, its length in words
            return NULL;
        }
        *nw = rd32(s + 4);
        uint32_t* w = (uint32_t*)malloc(*nw * sizeof(uint32_t));
        for (size_t j = 0; w && j < *nw; j++) {
            w[j] = rd32(s + 4 * j);
        }
        return w;
    }
    return NULL;
}

// What lsfg_chain.c binds for each shader, and its storage images' format (DXBC doesn't say it).
typedef struct {
    uint16_t id;
    uint8_t cbs, samplers, textures, uavs, format;
} layout_t;

static const layout_t kLayouts[] = {
    {255, 1, 1, 1, 7, FMT_R8},      {256, 1, 2, 5, 1, FMT_UNKNOWN}, {280, 1, 2, 5, 3, FMT_RGBA8},
    {281, 1, 2, 6, 1, FMT_RGBA8},   {282, 0, 1, 3, 2, FMT_RGBA8},   {283, 0, 1, 2, 2, FMT_RGBA8},
    {284, 0, 1, 2, 2, FMT_RGBA8},   {285, 1, 2, 4, 1, FMT_RGBA16F}, {286, 0, 1, 3, 2, FMT_RGBA8},
    {287, 0, 1, 2, 2, FMT_RGBA8},   {288, 0, 1, 2, 2, FMT_RGBA8},   {289, 1, 2, 4, 1, FMT_RGBA16F},
    {290, 0, 1, 1, 1, FMT_RGBA8},   {291, 0, 1, 1, 1, FMT_RGBA8},   {292, 0, 1, 1, 2, FMT_RGBA8},
    {293, 0, 1, 2, 2, FMT_RGBA8},   {294, 0, 1, 1, 1, FMT_RGBA8},   {295, 0, 1, 1, 1, FMT_RGBA8},
    {296, 0, 1, 1, 1, FMT_RGBA8},   {297, 1, 2, 2, 1, FMT_RGBA16F}, {298, 0, 1, 6, 2, FMT_RGBA8},
    {299, 0, 1, 2, 2, FMT_RGBA8},   {300, 0, 1, 2, 2, FMT_RGBA8},   {301, 0, 1, 2, 2, FMT_RGBA8},
    {302, 1, 1, 2, 6, FMT_R8},
};

uint32_t* lsfg_dxbc_translate(uint32_t id, const uint8_t* p, size_t n, int fp16,
                              uint32_t* nwords) {
    const layout_t* l = NULL;
    for (size_t i = 0; i < sizeof(kLayouts) / sizeof(kLayouts[0]); i++) {
        if (kLayouts[i].id == id) {
            l = &kLayouts[i];
        }
    }
    *nwords = 0;
    size_t nw = 0;
    uint32_t* w = l ? read_shex(p, n, &nw) : NULL;
    ctx_t* c = (ctx_t*)calloc(1, sizeof(*c));
    uint32_t* slots = (uint32_t*)calloc(DECL_SLOTS, sizeof(uint32_t));
    uint32_t* out = NULL;
    if (w && c && slots) {
        c->w = w;
        c->nw = nw;
        c->slots = slots;
        c->fp16 = fp16;
        c->storage_format = l->format;
        c->next_id = 1;
        c->glsl = new_id(c);
        if (translate(c) && (c->cb_regs != 0) == l->cbs && c->nsamplers == l->samplers &&
            c->ntextures == l->textures && c->nuavs == l->uavs) {
            out = finish(c, nwords);
        }
    }
    if (c) {
        for (int i = 0; i < c->nifs; i++) {
            free(c->ifs[i].saved);
        }
        free(c->deco.w);
        free(c->decls.w);
        free(c->body.w);
        free(c->r);
    }
    free(slots);
    free(c);
    free(w);
    return out;
}
