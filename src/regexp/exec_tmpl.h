static inline u32 FN(next_cp)(const CH* s, i32 n, i32* p) {
    u32 c = s[(*p)++];
    if (WIDE && is_lead(c) && *p < n && is_trail(s[*p]))
        c = join_pair(c, s[(*p)++]);
    return c;
}

static inline u32 FN(prev_cp)(const CH* s, i32* p) {
    u32 c = s[--*p];
    if (WIDE && is_trail(c) && *p > 0 && is_lead(s[*p - 1]))
        c = join_pair(s[--*p], c);
    return c;
}

static inline U8x16 FN(load_units)(const CH* s) {
#if WIDE
    U16x8 v[2];
    memcpy(v, s, sizeof v);
    return simd_narrow(v[0], v[1]) | simd_narrow((U16x8)(v[0] > 255), (U16x8)(v[1] > 255));
#else
    return simd_load(s);
#endif
}

static inline i32 FN(scan_set)(const RSet* set, const CH* s, i32 p, i32 lim) {
    if (set->all)
        return lim;
    if (lim - p > SHORT_RUN) {
        for (i32 end = p + SHORT_RUN; p < end; p++)
            if (!rset_has(set, s[p]))
                return p;
        while (lim - p >= 16) {
            U8x16 v = FN(load_units)(s + p), out = ~rset_bytes(set, v);
            if (WIDE)
                out |= simd_is(v, 255);
            unsigned n = simd_first(out);
            p += (i32)n;
            if (n < 16 && !rset_has(set, s[p]))
                return p;
            p += n < 16;
        }
    }
    while (p < lim && rset_has(set, s[p]))
        p++;
    return p;
}

static i32 FN(backref)(const CH* s, i32 n, i32 p, i32 from, i32 to, u32 flags) {
    i32 len = to - from, q = p;
    if (flags & REF_BACK) {
        q = p - len;
        if (q < 0)
            return -1;
    } else if (len > n - p)
        return -1;
    if (!len)
        return p;
    if (!(flags & REF_ICASE)) {
        if (memcmp(s + from, s + q, (size_t)len * sizeof *s))
            return -1;
    } else {
        bool uni = flags & REF_UNICODE;
        for (i32 a = from, b = q; a < to;) {
            u32 x, y;
            if (uni) {
                x = FN(next_cp)(s, to, &a);
                y = FN(next_cp)(s, q + len, &b);
            } else {
                x = s[a++];
                y = s[b++];
            }
            if (x != y && re_canon(x, uni) != re_canon(y, uni))
                return -1;
        }
    }
    if (WIDE && (flags & REF_UNICODE)) {
        i32 e = flags & REF_BACK ? q : q + len;
        if (e > 0 && e < n && is_trail(s[e]) && is_lead(s[e - 1]))
            return -1;
    }
    return flags & REF_BACK ? q : q + len;
}

static int FN(run)(Run* r, const CH* s, const i32 n, i32 p) {
    const Regexp* re = r->re;
    const u32* code  = re->code;
    const RSet* sets = re->sets;
    i32* regs        = r->regs;
    u32* stk         = r->stk;
    size_t sp = 0, room = r->cap - 8;
    i32 budget = r->budget;
    u32 pc     = 0, w, arg;
    const RSet* set;
    u32 min, max, fw, fl;
    i32 q, least, from;

#define ROOM(k)                                                                                    \
    do {                                                                                           \
        if (UNLIKELY(sp + (k) > room)) {                                                           \
            if (!grow_stack(r, sp + (k) + 16))                                                     \
                goto stop;                                                                         \
            stk  = r->stk;                                                                         \
            room = r->cap - 8;                                                                     \
        }                                                                                          \
    } while (0)
#define PUSH2(a, b)                                                                                \
    do {                                                                                           \
        ROOM(0);                                                                                   \
        stk[sp]     = (u32)(a);                                                                    \
        stk[sp + 1] = (b);                                                                         \
        sp += 2;                                                                                   \
    } while (0)
#define PUSH3(a, b, c)                                                                             \
    do {                                                                                           \
        ROOM(0);                                                                                   \
        stk[sp]     = (u32)(a);                                                                    \
        stk[sp + 1] = (u32)(b);                                                                    \
        stk[sp + 2] = (c);                                                                         \
        sp += 3;                                                                                   \
    } while (0)
#define CHOICE(pos, to) PUSH2(pos, (to) << 2 | T_CHOICE)
#define SETREG(i, v)                                                                               \
    do {                                                                                           \
        if (sp)                                                                                    \
            PUSH2(regs[i], (u32)(i) << 2 | T_UNDO);                                                \
        else                                                                                       \
            r->dirty = true;                                                                       \
        regs[i] = (v);                                                                             \
    } while (0)
#define SPEND(k)                                                                                   \
    do {                                                                                           \
        if (UNLIKELY((budget -= (i32)(k)) < 0)) {                                                  \
            if (!tick(r))                                                                          \
                goto stop;                                                                         \
            budget = r->budget;                                                                    \
        }                                                                                          \
    } while (0)

    for (;;) {
        w   = code[pc];
        arg = w >> 8;
        switch ((enum Op)(w & 0xFF)) {
        case OP_FAIL:
            goto fail;
        case OP_MATCH:
            regs[1]   = p;
            r->budget = budget;
            return 1;

        case OP_CHAR:
            if (p >= n || s[p] != arg)
                goto fail;
            p++;
            pc++;
            continue;
        case OP_CHAR_B:
            if (p <= 0 || s[p - 1] != arg)
                goto fail;
            p--;
            pc++;
            continue;
        case OP_BIT:
            if (p >= n || (s[p] & ~(1u << (arg >> 16))) != (arg & 0xFFFF))
                goto fail;
            p++;
            pc++;
            continue;
        case OP_BIT_B:
            if (p <= 0 || (s[p - 1] & ~(1u << (arg >> 16))) != (arg & 0xFFFF))
                goto fail;
            p--;
            pc++;
            continue;
        case OP_STR: {
            if ((u32)(n - p) < arg)
                goto fail;
            const u16* lit = (const u16*)(code + pc + 1);
            if (WIDE) {
                if (memcmp(s + p, lit, 2 * arg))
                    goto fail;
            } else
                for (u32 i = 0; i < arg; i++)
                    if (s[p + (i32)i] != lit[i])
                        goto fail;
            p += (i32)arg;
            pc += 1 + (arg + 1) / 2;
            continue;
        }
        case OP_SET:
            if (p >= n || !rset_has(&sets[arg], s[p]))
                goto fail;
            p++;
            pc++;
            continue;
        case OP_SET_B:
            if (p <= 0 || !rset_has(&sets[arg], s[p - 1]))
                goto fail;
            p--;
            pc++;
            continue;
        case OP_SETU:
            if (p >= n || !rset_has(&sets[arg], FN(next_cp)(s, n, &p)))
                goto fail;
            pc++;
            continue;
        case OP_SETU_B:
            if (p <= 0 || !rset_has(&sets[arg], FN(prev_cp)(s, &p)))
                goto fail;
            pc++;
            continue;

        case OP_GREEDY:
            set = &sets[arg];
            min = code[pc + 1];
            max = code[pc + 2];
            fw  = code[pc + 3];
            fl  = code[pc + 4];
            q = least = from = p;
            if ((fl & 1) && WIDE) {
                u32 k = 0;
                for (; k < max && q < n; k++) {
                    i32 t = q;
                    if (!rset_has(set, FN(next_cp)(s, n, &t)))
                        break;
                    q = t;
                    if (k + 1 == min)
                        least = q;
                }
                if (k < min)
                    goto fail;
            } else {
                if (min > (u32)(n - p))
                    goto fail;
                least = p + (i32)min;
                q     = FN(scan_set)(set, s, p, max > (u32)(n - p) ? n : p + (i32)max);
                if (q < least)
                    goto fail;
            }
            SPEND((q - from) >> 3);
            p = q;
            if (fl & 2) {
                pc += 5;
                continue;
            }
        give_back:
            if (fw) {
                from = p;
                while (p >= n || !first_has(&re->firsts[fw], s[p])) {
                    if (p <= least)
                        goto fail;
                    p--;
                    if (WIDE && (fl & 1) && p > least && is_trail(s[p]) && is_lead(s[p - 1]))
                        p--;
                }
                SPEND((from - p) >> 3);
            }
            if (p > least)
                PUSH3(least, p, pc << 2 | T_GREEDY);
            pc += 5;
            continue;
        case OP_LAZY:
            set = &sets[arg];
            min = code[pc + 1];
            max = code[pc + 2];
            fw  = code[pc + 3];
            fl  = code[pc + 4];
            if ((fl & 1) && WIDE) {
                for (u32 k = 0; k < min; k++)
                    if (p >= n || !rset_has(set, FN(next_cp)(s, n, &p)))
                        goto fail;
            } else {
                if (min > (u32)(n - p))
                    goto fail;
                q = p + (i32)min;
                if (FN(scan_set)(set, s, p, q) != q)
                    goto fail;
                p = q;
            }
            max = max == RE_INF ? RE_INF : max - min;
        take_more:
            from = p;
            while (fw && (p >= n || !first_has(&re->firsts[fw], s[p]))) {
                if (p >= n || !max)
                    goto fail;
                i32 t = p + 1;
                if (!rset_has(set, WIDE && (fl & 1) ? FN(next_cp)(s, n, (t = p, &t)) : s[p]))
                    goto fail;
                p = t;
                max--;
            }
            SPEND((p - from) >> 3);
            if (max && p < n)
                PUSH3(p, max, pc << 2 | T_LAZY);
            pc += 5;
            continue;

        case OP_JMP:
            pc = arg;
            continue;
        case OP_SPLIT:
            CHOICE(p, arg);
            pc++;
            continue;
        case OP_SPLIT_LAZY:
            CHOICE(p, pc + 1);
            pc = arg;
            continue;
        case OP_SPLIT_IF:
            if (p >= n || !first_has(&re->firsts[code[pc + 1]], s[p])) {
                pc = arg;
                continue;
            }
            CHOICE(p, arg);
            pc += 2;
            continue;
        case OP_ONLY_IF:
            if (p >= n || !first_has(&re->firsts[code[pc + 1]], s[p]))
                pc = arg;
            else
                pc += 2;
            continue;
        case OP_LAZY_IF:
            if (p >= n || !first_has(&re->firsts[code[pc + 1]], s[p])) {
                pc += 2;
                continue;
            }
            CHOICE(p, pc + 2);
            pc = arg;
            continue;

        case OP_SAVE:
            SETREG(arg, p);
            pc++;
            continue;
        case OP_ZERO:
            SETREG(arg, 0);
            pc++;
            continue;
        case OP_CLEAR: {
            u32 end = code[pc + 1];
            for (; arg < end; arg++)
                if (regs[arg] != -1)
                    SETREG(arg, -1);
            pc += 2;
            continue;
        }
        case OP_MOVED:
            if (regs[arg] == p)
                goto fail;
            pc++;
            continue;
        case OP_LOOP: {
            u32 lo = code[pc + 2], hi = code[pc + 3];
            i32 k      = regs[arg] < INT32_MAX ? regs[arg] + 1 : INT32_MAX;
            bool empty = code[pc + 1] != RE_INF && regs[code[pc + 1]] == p;
            SPEND(1);
            if (empty) {
                if ((u32)k > lo)
                    goto fail;
                if (lo - (u32)k > (u32)n + 2)
                    k = (i32)(lo - (u32)n - 2);
            }
            SETREG(arg, k);
            if ((u32)k < lo) {
                pc = code[pc + 4];
                continue;
            }
            if ((u32)k < hi) {
                if (code[pc + 5])
                    CHOICE(p, code[pc + 4]);
                else {
                    CHOICE(p, pc + 6);
                    pc = code[pc + 4];
                    continue;
                }
            }
            pc += 6;
            continue;
        }

        case OP_LOOK:
            regs[arg]     = (i32)sp;
            regs[arg + 1] = p;
            r->dirty      = true;
            pc++;
            continue;
        case OP_LOOK_END: {
            size_t base = (size_t)regs[arg], to = sp;
            p = regs[arg + 1];
            if (code[pc + 1]) {
                for (size_t i = sp; i > base;) {
                    u32 top = stk[i - 1], tag = top & 3;
                    if (tag == T_UNDO && (top >> 2) < 2 * re->ncaps) {
                        stk[--to] = top;
                        stk[--to] = stk[i - 2];
                    }
                    i -= tag < T_GREEDY ? 2 : 3;
                }
                memmove(stk + base, stk + to, (sp - to) * 4);
                SPEND((sp - base) >> 3);
                sp = base + (sp - to);
            } else
                sp = base;
            pc += 2;
            continue;
        }
        case OP_NLOOK:
            regs[arg] = (i32)sp;
            r->dirty  = true;
            CHOICE(p, code[pc + 1]);
            pc += 2;
            continue;
        case OP_NLOOK_END: {
            size_t base = (size_t)regs[arg];
            SPEND((sp - base) >> 3);
            while (sp > base) {
                u32 top = stk[sp - 1], tag = top & 3;
                if (tag == T_UNDO)
                    regs[top >> 2] = (i32)stk[sp - 2];
                sp -= tag < T_GREEDY ? 2 : 3;
            }
            goto fail;
        }

        case OP_BOL:
            if (p)
                goto fail;
            pc++;
            continue;
        case OP_EOL:
            if (p != n)
                goto fail;
            pc++;
            continue;
        case OP_MBOL:
            if (p && !is_newline(s[p - 1]))
                goto fail;
            pc++;
            continue;
        case OP_MEOL:
            if (p != n && !is_newline(s[p]))
                goto fail;
            pc++;
            continue;
        case OP_WORDB: {
            bool a = p > 0 && is_word(s[p - 1], arg & 2), b = p < n && is_word(s[p], arg & 2);
            if ((a != b) == (arg & 1))
                goto fail;
            pc++;
            continue;
        }
        case OP_BACKREF: {
            u32 cnt = code[pc + 1];
            for (u32 i = 0; i < cnt; i++) {
                const i32* cap = &regs[2 * code[pc + 2 + i]];
                if (cap[0] < 0 || cap[1] < 0)
                    continue;
                if (cap[1] - cap[0] <= (arg & REF_BACK ? p : n - p))
                    SPEND((cap[1] - cap[0]) >> 3);
                p = FN(backref)(s, n, p, cap[0], cap[1], arg);
                break;
            }
            if (p < 0)
                goto fail;
            pc += 2 + cnt;
            continue;
        }
        }

    fail:
        SPEND(1);
        for (;;) {
            if (!sp) {
                r->budget = budget;
                return 0;
            }
            u32 top = stk[sp - 1];
            pc      = top >> 2;
            if ((top & 3) == T_UNDO) {
                regs[pc] = (i32)stk[sp - 2];
                sp -= 2;
                continue;
            }
            if ((top & 3) == T_CHOICE) {
                p = (i32)stk[sp - 2];
                sp -= 2;
                break;
            }
            set = &sets[code[pc] >> 8];
            fw  = code[pc + 3];
            fl  = code[pc + 4];
            if ((top & 3) == T_GREEDY) {
                p     = (i32)stk[sp - 2];
                least = (i32)stk[sp - 3];
                sp -= 3;
                p--;
                if (WIDE && (fl & 1) && p > least && is_trail(s[p]) && is_lead(s[p - 1]))
                    p--;
                goto give_back;
            }
            max = stk[sp - 2];
            p   = (i32)stk[sp - 3];
            sp -= 3;
            if (!rset_has(set, WIDE && (fl & 1) ? FN(next_cp)(s, n, &p) : s[p++]))
                goto fail;
            max--;
            goto take_more;
        }
    }
stop:
    return -1;
#undef ROOM
#undef PUSH2
#undef PUSH3
#undef CHOICE
#undef SETREG
#undef SPEND
}

static i32 FN(find_unit)(const CH* s, i32 p, i32 n, u16 c) {
#if WIDE
    for (; n - p >= 16; p += 16) {
        u16 any = 0;
        for (int i = 0; i < 16; i++)
            any |= (u16) - (s[p + i] == c);
        if (any)
            break;
    }
    while (p < n && s[p] != c)
        p++;
    return p;
#else
    const u8* q = c < 256 && p < n ? memchr(s + p, c, (size_t)(n - p)) : NULL;
    return q ? (i32)(q - s) : n;
#endif
}

static inline bool FN(heads_fit)(const Regexp* re, const CH* s, i32 p) {
    u8 bits = re->head_all;
    for (u32 k = 0; k < re->nheads; k++) {
        u32 u = s[p + re->head_at[k]];
        bits &= (u8)((WIDE && u > 255 ? re->head_high : re->head_map[u]) | ~(1u << k));
    }
    return bits == re->head_all;
}

static i32 FN(find_heads)(const Regexp* re, const CH* s, i32 n, i32 p) {
    const i32 last  = n - (i32)re->least;
    const U8x16 low = simd_load(re->head_low), top = simd_load(re->head_top);
    for (; last - p >= 15; p += 16) {
        U8x16 miss = {0};
        for (u32 k = 0; k < re->nheads; k++) {
            U8x16 v = FN(load_units)(s + p + re->head_at[k]);
            U8x16 m = simd_lookup(low, v & simd_all(15)) & simd_lookup(top, v >> 4);
            miss |= (U8x16)((m & simd_all((u8)(1 << k))) == simd_all(0));
        }
        for (unsigned i; (i = simd_first(~miss)) < 16; miss[i] = 255)
            if (FN(heads_fit)(re, s, p + (i32)i))
                return p + (i32)i;
    }
    for (; p <= last; p++)
        if (FN(heads_fit)(re, s, p))
            return p;
    return -1;
}

static i32 FN(candidate)(const Regexp* re, const CH* s, i32 n, i32 p) {
    if (re->nprefix) {
        u32 len = re->nprefix;
        for (;; p++) {
            p = FN(find_unit)(s, p, n, re->prefix[0]);
            if ((u32)(n - p) < len)
                return -1;
            u32 i = 1;
            while (i < len && s[p + (i32)i] == re->prefix[i])
                i++;
            if (i == len)
                return p;
        }
    }
    if (re->nheads)
        return FN(find_heads)(re, s, n, p);
    if (re->has_first) {
        const u8* map  = re->first_map;
        const First* f = &re->first;
        while (p < n && !(WIDE && s[p] > 0xFF ? first_has(f, s[p]) : map[(u8)s[p]]))
            p++;
        return p < n ? p : -1;
    }
    return p;
}

static int FN(search)(Run* r, const CH* s, i32 n, i32 p) {
    const Regexp* re = r->re;
    bool uni = WIDE && (re->flags & (RE_UNICODE | RE_SETS)), sticky = re->flags & RE_STICKY;
    if (uni && p > 0 && p < n && is_trail(s[p]) && is_lead(s[p - 1]))
        p--;
    for (;; p++) {
        if (!sticky) {
            i32 q = re->anchored && p ? -1 : FN(candidate)(re, s, n, p);
            if (q < 0)
                return 0;
            if (uni && q > p && q < n && is_trail(s[q]) && is_lead(s[q - 1])) {
                p = q;
                continue;
            }
            r->budget -= (q - p) >> 4;
            p = q;
        }
        int res = FN(run)(r, s, n, p);
        if (res) {
            r->regs[0] = p;
            return res;
        }
        if (sticky || p >= n)
            return 0;
        if (r->dirty) {
            memset(r->regs, 0xFF, re->nregs * sizeof *r->regs);
            r->dirty = false;
        }
        if (re->run) {
            p = FN(scan_set)(re->run, s, p, n);
            if (p == n)
                return 0;
        } else if (uni && is_lead(s[p]) && p + 1 < n && is_trail(s[p + 1]))
            p++;
    }
}
