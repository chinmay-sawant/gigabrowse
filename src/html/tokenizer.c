#include "tokenizer.h"
#include "entities.h"

enum {
    X_NUL     = 1,
    X_TEXT    = 2,
    X_RAW     = 4,
    X_CDATA   = 8,
    X_NAME    = 16,
    X_COMMENT = 32,
    X_UNQ     = 64,
    X_DASH    = 128
};

static const u8 cls[256] = {
    ['\0'] = 0xFF,
    ['\r'] = 0xFF,
    ['\t'] = X_NAME | X_UNQ,
    ['\n'] = X_NAME | X_UNQ,
    ['\f'] = X_NAME | X_UNQ,
    [' ']  = X_NAME | X_UNQ,
    ['<']  = X_TEXT | X_RAW | X_COMMENT | X_DASH,
    ['&']  = X_TEXT | X_UNQ,
    [']']  = X_CDATA,
    ['-']  = X_COMMENT | X_DASH,
    ['/']  = X_NAME,
    ['>']  = X_NAME | X_UNQ,
    ['=']  = X_NAME,
};

/**
 * Return the first byte from p on whose class is in stop, or end.
 * @param p (const char*)
 * @param end (const char*)
 * @param stop (u8)
 * @return (const char*)
 */
static const char* run_end(const char* p, const char* end, u8 stop) {
    while (p < end && !(cls[(u8)*p] & stop))
        p++;
    return p;
}

/**
 * Text is most of a page: test 8 bytes at a time for '<', '&', '\r' and NUL.
 * @param p (const char*)
 * @param end (const char*)
 * @return (const char*)
 */
static const char* text_end(const char* p, const char* end) {
    const u64 ones = 0x0101010101010101ull, high = 0x8080808080808080ull;
    for (; end - p >= 8; p += 8) {
        u64 w, a, b, c;
        memcpy(&w, p, 8);
        a = w ^ ones * '<';
        b = w ^ ones * '&';
        c = w ^ ones * '\r';
        if ((((w - ones) & ~w) | ((a - ones) & ~a) | ((b - ones) & ~b) | ((c - ones) & ~c)) & high)
            break;
    }
    return run_end(p, end, X_TEXT);
}

/**
 * Return the first byte that ends plain text in a value quoted by q, or end.
 * @param p (const char*)
 * @param end (const char*)
 * @param q (char)
 * @return (const char*)
 */
static const char* quoted_end(const char* p, const char* end, char q) {
    while (p < end && *p != q && *p != '&' && *p != '\r' && *p)
        p++;
    return p;
}

/**
 * Append n bytes in ASCII lowercase.
 * @param b (Buf*)
 * @param p (const char*)
 * @param n (size_t)
 * @return (void)
 */
static void put_lower(Buf* b, const char* p, size_t n) {
    buf_reserve(b, n);
    for (size_t i = 0; i < n; i++)
        b->p[b->n++] = (char)ch_lower((u8)p[i]);
}

#define FFFD S("\xEF\xBF\xBD")

/**
 * Pass text to the sink unless it is empty.
 * @param t (Tokenizer*)
 * @param s (Str)
 * @return (void)
 */
static void emit(Tokenizer* t, Str s) {
    if (s.n)
        t->sink.chars(t->sink.ud, s);
}

/**
 * Start a start or end tag token.
 * @param t (Tokenizer*)
 * @param is_end (bool)
 * @return (void)
 */
static void tag_begin(Tokenizer* t, bool is_end) {
    t->is_end       = is_end;
    t->self_closing = false;
    t->name.n = t->vals.n = t->attrs.n = 0;
    t->val_off                         = SIZE_MAX;
    if (t->seen.n)
        amap_free(&t->seen);
}

/**
 * Finish the current attribute, dropping the value of a duplicate.
 * @param t (Tokenizer*)
 * @return (void)
 */
static void attr_end(Tokenizer* t) {
    if (t->val_off == SIZE_MAX)
        return;
    if (t->dup_attr)
        t->vals.n = t->val_off;
    else
        vec_last(&t->attrs).len = t->vals.n - t->val_off;
    t->val_off = SIZE_MAX;
}

/**
 * Start the name of a new attribute, in tmp.
 * @param t (Tokenizer*)
 * @return (void)
 */
static void attr_begin(Tokenizer* t) {
    attr_end(t);
    t->tmp.n = 0;
}

/**
 * Finish the attribute name and mark it when it is a duplicate.
 * @param t (Tokenizer*)
 * @return (void)
 */
static void attr_name_end(Tokenizer* t) {
    Atom a = atom(buf_str(&t->tmp));

    enum { MANY = 24 };

    t->dup_attr = false;
    if (t->attrs.n < MANY) {
        for (size_t i = 0; i < t->attrs.n && !t->dup_attr; i++)
            t->dup_attr = t->attrs.p[i].name == a;
    } else {
        if (t->attrs.n == MANY)
            for (size_t i = 0; i < MANY; i++)
                *amap_put(&t->seen, t->attrs.p[i].name) = 1;
        u64* v      = amap_put(&t->seen, a);
        t->dup_attr = *v;
        *v          = 1;
    }
    t->val_off = t->vals.n;
    if (!t->dup_attr)
        vec_push(&t->attrs, (RawAttr){a, t->vals.n, 0});
}

/**
 * Pass the tag token to the sink; end tags lose their attributes.
 * @param t (Tokenizer*)
 * @return (void)
 */
static void emit_tag(Tokenizer* t) {
    attr_end(t);
    Token k = {.type = t->is_end ? TK_END : TK_START, .self_closing = t->self_closing};
    k.tag   = atom(buf_str(&t->name));
    if (!t->is_end) {
        t->last_start = k.tag;
        t->out.n      = 0;
        for (size_t i = 0; i < t->attrs.n; i++) {
            RawAttr* a = &t->attrs.p[i];
            vec_push(&t->out,
                     (TokAttr){a->name, a->len ? str_n(t->vals.p + a->off, a->len) : (Str){"", 0}});
        }
        k.attrs  = t->out.p;
        k.nattrs = t->out.n;
    }
    t->sink.token(t->sink.ud, &k);
}

/**
 * Pass data to the sink as a comment.
 * @param t (Tokenizer*)
 * @return (void)
 */
static void emit_comment(Tokenizer* t) {
    t->sink.token(t->sink.ud,
                  &(Token){.type = TK_COMMENT, .data = t->data.n ? buf_str(&t->data) : S("")});
}

/**
 * Pass name and data to the sink as a processing instruction.
 * @param t (Tokenizer*)
 * @return (void)
 */
static void emit_pi(Tokenizer* t) {
    t->sink.token(t->sink.ud, &(Token){.type = TK_PI,
                                       .name = buf_str(&t->name),
                                       .data = t->data.n ? buf_str(&t->data) : S("")});
}

/**
 * Return the text of b, with NULL p when it is missing instead of empty.
 * @param b (const Buf*)
 * @param has (bool)
 * @return (Str)
 */
static Str present(const Buf* b, bool has) {
    return !has ? (Str){0} : b->n ? buf_str(b) : (Str){"", 0};
}

/**
 * Start a doctype token without any identifier.
 * @param t (Tokenizer*)
 * @return (void)
 */
static void doctype_begin(Tokenizer* t) {
    t->name.n = t->pub.n = t->sys.n = 0;
    t->has_name = t->has_pub = t->has_sys = t->force_quirks = false;
}

/**
 * Pass the doctype token to the sink.
 * @param t (Tokenizer*)
 * @return (void)
 */
static void emit_doctype(Tokenizer* t) {
    t->sink.token(t->sink.ud, &(Token){.type         = TK_DOCTYPE,
                                       .name         = present(&t->name, t->has_name),
                                       .pub          = present(&t->pub, t->has_pub),
                                       .sys          = present(&t->sys, t->has_sys),
                                       .force_quirks = t->force_quirks});
}

/**
 * Append text of a character reference to the attribute value, or emit it.
 * @param t (Tokenizer*)
 * @param s (Str)
 * @return (void)
 */
static void ref_out(Tokenizer* t, Str s) {
    if (t->ret == S_VALUE_DQ || t->ret == S_VALUE_SQ || t->ret == S_VALUE_UNQ)
        buf_puts(&t->vals, s);
    else
        emit(t, s);
}

/**
 * Output the characters matched so far as plain text and leave the reference.
 * @param t (Tokenizer*)
 * @return (void)
 */
static void ref_flush(Tokenizer* t) {
    ref_out(t, buf_str(&t->tmp));
    t->state = t->ret;
}

/**
 * Narrows the range of names that start with the k characters matched so far plus c.
 * @param t (Tokenizer*)
 * @param c (u8)
 * @return (bool)
 */
static bool named_step(Tokenizer* t, u8 c) {
    size_t k = t->tmp.n - 1;
    int lo = t->ent_lo, hi = t->ent_hi;
    if (k >= sizeof html_entities[0].name)
        return false;
    for (int h = hi; lo < h;) {
        int m = (lo + h) / 2;
        if ((u8)html_entities[m].name[k] < c)
            lo = m + 1;
        else
            h = m;
    }
    for (int l = lo; l < hi;) {
        int m = (l + hi) / 2;
        if ((u8)html_entities[m].name[k] <= c)
            l = m + 1;
        else
            hi = m;
    }
    if (lo >= hi)
        return false;
    t->ent_lo = lo;
    t->ent_hi = hi;
    buf_putc(&t->tmp, (char)c);
    if (html_entities[lo].len == k + 1)
        t->ent_best = lo;
    return true;
}

/**
 * next: the character after the ones in tmp, or -1
 * @param t (Tokenizer*)
 * @param next (int)
 * @return (void)
 */
static void named_end(Tokenizer* t, int next) {
    if (t->ent_best < 0) {
        ref_flush(t);
        t->state = S_AMBIGUOUS_AMP;
        return;
    }
    const HtmlEntity* e = &html_entities[t->ent_best];
    Str rest            = str_sub(buf_str(&t->tmp), 1u + e->len, t->tmp.n);
    if (rest.n)
        next = (u8)rest.p[0];
    bool in_attr = t->ret == S_VALUE_DQ || t->ret == S_VALUE_SQ || t->ret == S_VALUE_UNQ;
    if (in_attr && e->name[e->len - 1] != ';' &&
        (next == '=' || ch_alpha(next) || ch_digit(next))) {
        ref_flush(t);
        return;
    }
    ref_out(t, str_n(e->utf8, e->ulen));
    ref_out(t, rest);
    t->state = t->ret;
}

/**
 * Output the character of a numeric reference, with the replacements of the standard.
 * @param t (Tokenizer*)
 * @return (void)
 */
static void num_end(Tokenizer* t) {
    static const u16 c1[32] = {0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                               0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017D, 0,
                               0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                               0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178};
    u32 c                   = t->code;
    if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF))
        c = CP_BAD;
    else if (c >= 0x80 && c < 0xA0 && c1[c - 0x80])
        c = c1[c - 0x80];
    char u[4];
    ref_out(t, str_n(u, (size_t)utf8_put(u, c)));
    t->state = t->ret;
}

/**
 * Extends tmp by c if that is still a prefix of word. word is upper case or symbols.
 * @param tmp (const Buf*)
 * @param c (u8)
 * @param word (Str)
 * @param any_case (bool)
 * @return (bool)
 */
static bool prefix_step(const Buf* tmp, u8 c, Str word, bool any_case) {
    if (tmp->n >= word.n ||
        (any_case ? ch_lower(c) != ch_lower(word.p[tmp->n]) : c != (u8)word.p[tmp->n]))
        return false;
    Str have = buf_str(tmp), want = str_sub(word, 0, tmp->n);
    return any_case ? str_ieq(have, want) : str_eq(have, want);
}

/**
 * Consumes the top segment until it runs out or a token has been emitted; a token may have changed
 * the segments.
 * @param t (Tokenizer*)
 * @return (void)
 */
static void lex(Tokenizer* t) {
    size_t gi        = t->segs.n - 1;
    const char *base = t->segs.p[gi].b.p, *p = base + t->segs.p[gi].pos,
               *end = base + t->segs.p[gi].b.n, *q;
#define GO(s)                                                                                      \
    {                                                                                              \
        t->state = (s);                                                                            \
        continue;                                                                                  \
    }
#define EMIT_AND_RETURN(call)                                                                      \
    {                                                                                              \
        t->state          = S_DATA;                                                                \
        t->segs.p[gi].pos = (size_t)(p + 1 - base);                                                \
        call;                                                                                      \
        return;                                                                                    \
    }
    while (p < end) {
        u8 c = (u8)*p;
        if (t->skip_lf) {
            t->skip_lf = false;
            if (c == '\n') {
                p++;
                continue;
            }
        }
        bool cr = c == '\r';
        if (cr)
            c = '\n';
        const char ch = (char)c;
        switch (t->state) {
        case S_DATA:
            q = text_end(p, end);
            if (q > p) {
                emit(t, str_n(p, (size_t)(q - p)));
                p = q;
                continue;
            }
            if (c == '<')
                t->state = S_TAG_OPEN;
            else if (c == '&') {
                t->ret   = S_DATA;
                t->state = S_CHARREF;
            } else
                emit(t, str_n(&ch, 1));
            break;
        case S_RCDATA:
            q = text_end(p, end);
            if (q > p) {
                emit(t, str_n(p, (size_t)(q - p)));
                p = q;
                continue;
            }
            if (c == '<') {
                t->text_state = S_RCDATA;
                t->state      = S_TEXT_LT;
            } else if (c == '&') {
                t->ret   = S_RCDATA;
                t->state = S_CHARREF;
            } else
                emit(t, c ? str_n(&ch, 1) : FFFD);
            break;
        case S_RAWTEXT:
        case S_SCRIPT:
            q = run_end(p, end, X_RAW);
            if (q > p) {
                emit(t, str_n(p, (size_t)(q - p)));
                p = q;
                continue;
            }
            if (c == '<') {
                t->text_state = t->state;
                t->state      = S_TEXT_LT;
            } else
                emit(t, c ? str_n(&ch, 1) : FFFD);
            break;
        case S_PLAINTEXT:
            q = run_end(p, end, X_NUL);
            if (q > p) {
                emit(t, str_n(p, (size_t)(q - p)));
                p = q;
                continue;
            }
            emit(t, c ? str_n(&ch, 1) : FFFD);
            break;
        case S_CDATA:
            q = run_end(p, end, X_CDATA);
            if (q > p) {
                emit(t, str_n(p, (size_t)(q - p)));
                p = q;
                continue;
            }
            if (c == ']')
                t->state = S_CDATA_BRACKET;
            else
                emit(t, str_n(&ch, 1));
            break;
        case S_CDATA_BRACKET:
            if (c != ']') {
                emit(t, S("]"));
                GO(S_CDATA);
            }
            t->state = S_CDATA_END;
            break;
        case S_CDATA_END:
            if (c == ']') {
                emit(t, S("]"));
                break;
            }
            if (c != '>') {
                emit(t, S("]]"));
                GO(S_CDATA);
            }
            t->state = S_DATA;
            break;

        case S_TAG_OPEN:
            if (ch_alpha(c)) {
                tag_begin(t, false);
                GO(S_TAG_NAME);
            }
            if (c == '/')
                t->state = S_END_TAG_OPEN;
            else if (c == '!') {
                t->tmp.n = 0;
                t->state = S_MARKUP_DECL;
            } else if (c == '?') {
                t->tmp.n = 0;
                t->state = S_PI_OPEN;
            } else {
                emit(t, S("<"));
                GO(S_DATA);
            }
            break;
        case S_END_TAG_OPEN:
            if (ch_alpha(c)) {
                tag_begin(t, true);
                GO(S_TAG_NAME);
            }
            if (c != '>') {
                t->data.n = 0;
                GO(S_BOGUS_COMMENT);
            }
            t->state = S_DATA;
            break;
        case S_TAG_NAME:
            q = run_end(p, end, X_NAME);
            while (q < end && *q == '=')
                q = run_end(q + 1, end, X_NAME);
            if (q > p) {
                put_lower(&t->name, p, (size_t)(q - p));
                p = q;
                continue;
            }
            if (c == '>')
                EMIT_AND_RETURN(emit_tag(t));
            if (c == '/')
                t->state = S_SELF_CLOSING;
            else if (!c)
                buf_puts(&t->name, FFFD);
            else
                t->state = S_BEFORE_ATTR;
            break;

        case S_TEXT_LT:
            if (c == '/') {
                t->tmp.n = 0;
                t->state = S_TEXT_END_OPEN;
                break;
            }
            if (c == '!' && t->text_state == S_SCRIPT) {
                emit(t, S("<!"));
                t->state = S_SCRIPT_ESC_START;
                break;
            }
            emit(t, S("<"));
            GO(t->text_state);
        case S_TEXT_END_OPEN:
            if (ch_alpha(c))
                GO(S_TEXT_END_NAME);
            emit(t, S("</"));
            GO(t->text_state);
        case S_TEXT_END_NAME:
            if (ch_alpha(c)) {
                buf_putc(&t->tmp, ch);
                break;
            }
            if ((ch_ws(c) || c == '/' || c == '>') && t->last_start &&
                str_ieq(buf_str(&t->tmp), atom_str(t->last_start))) {
                tag_begin(t, true);
                buf_puts(&t->name, atom_str(t->last_start));
                if (c == '>')
                    EMIT_AND_RETURN(emit_tag(t));
                t->state = c == '/' ? S_SELF_CLOSING : S_BEFORE_ATTR;
                break;
            }
            emit(t, S("</"));
            emit(t, buf_str(&t->tmp));
            GO(t->text_state);

        case S_SCRIPT_ESC_START:
        case S_SCRIPT_ESC_START_DASH:
            if (c != '-')
                GO(S_SCRIPT);
            emit(t, S("-"));
            t->state =
                t->state == S_SCRIPT_ESC_START ? S_SCRIPT_ESC_START_DASH : S_SCRIPT_ESC_DASH2;
            break;
        case S_SCRIPT_ESC:
        case S_SCRIPT_ESC_DASH:
        case S_SCRIPT_ESC_DASH2:
        case S_SCRIPT_DBL:
        case S_SCRIPT_DBL_DASH:
        case S_SCRIPT_DBL_DASH2: {
            bool dbl       = t->state >= S_SCRIPT_DBL;
            TokState plain = dbl ? S_SCRIPT_DBL : S_SCRIPT_ESC;
            if (c == '-') {
                emit(t, S("-"));
                if (t->state != plain + 2)
                    t->state++;
                break;
            }
            if (c == '>' && t->state == plain + 2) {
                emit(t, S(">"));
                t->state = S_SCRIPT;
                break;
            }
            if (c == '<') {
                if (dbl)
                    emit(t, S("<"));
                t->state = dbl ? S_SCRIPT_DBL_LT : S_SCRIPT_ESC_LT;
                break;
            }
            t->state = plain;
            q        = run_end(p, end, X_DASH);
            if (q > p) {
                emit(t, str_n(p, (size_t)(q - p)));
                p = q;
                continue;
            }
            emit(t, c ? str_n(&ch, 1) : FFFD);
            break;
        }
        case S_SCRIPT_ESC_LT:
            t->tmp.n = 0;
            if (c == '/') {
                t->text_state = S_SCRIPT_ESC;
                t->state      = S_TEXT_END_OPEN;
                break;
            }
            emit(t, S("<"));
            GO(ch_alpha(c) ? S_SCRIPT_DBL_START : S_SCRIPT_ESC);
        case S_SCRIPT_DBL_LT:
            if (c != '/')
                GO(S_SCRIPT_DBL);
            t->tmp.n = 0;
            emit(t, S("/"));
            t->state = S_SCRIPT_DBL_END;
            break;
        case S_SCRIPT_DBL_START:
        case S_SCRIPT_DBL_END: {
            bool starting = t->state == S_SCRIPT_DBL_START;
            if (ch_alpha(c))
                buf_putc(&t->tmp, (char)ch_lower(c));
            else if (ch_ws(c) || c == '/' || c == '>')
                t->state =
                    str_eq(buf_str(&t->tmp), S("script")) == starting ? S_SCRIPT_DBL : S_SCRIPT_ESC;
            else
                GO(starting ? S_SCRIPT_ESC : S_SCRIPT_DBL);
            emit(t, str_n(&ch, 1));
            break;
        }

        case S_BEFORE_ATTR:
            if (ch_ws(c))
                break;
            if (c == '/' || c == '>')
                GO(S_AFTER_ATTR_NAME);
            attr_begin(t);
            t->state = S_ATTR_NAME;
            if (c != '=')
                continue;
            buf_putc(&t->tmp, '=');
            break;
        case S_ATTR_NAME:
            q = run_end(p, end, X_NAME);
            if (q > p) {
                put_lower(&t->tmp, p, (size_t)(q - p));
                p = q;
                continue;
            }
            if (!c) {
                buf_puts(&t->tmp, FFFD);
                break;
            }
            attr_name_end(t);
            if (c != '=')
                GO(S_AFTER_ATTR_NAME);
            t->state = S_BEFORE_VALUE;
            break;
        case S_AFTER_ATTR_NAME:
            if (ch_ws(c))
                break;
            if (c == '>')
                EMIT_AND_RETURN(emit_tag(t));
            if (c == '/')
                t->state = S_SELF_CLOSING;
            else if (c == '=')
                t->state = S_BEFORE_VALUE;
            else {
                attr_begin(t);
                GO(S_ATTR_NAME);
            }
            break;
        case S_BEFORE_VALUE:
            if (ch_ws(c))
                break;
            if (c == '>')
                EMIT_AND_RETURN(emit_tag(t));
            if (c == '"')
                t->state = S_VALUE_DQ;
            else if (c == '\'')
                t->state = S_VALUE_SQ;
            else
                GO(S_VALUE_UNQ);
            break;
        case S_VALUE_DQ:
        case S_VALUE_SQ: {
            char quote = t->state == S_VALUE_DQ ? '"' : '\'';
            q          = quoted_end(p, end, quote);
            if (q > p) {
                buf_put(&t->vals, p, (size_t)(q - p));
                p = q;
                continue;
            }
            if (ch == quote)
                t->state = S_AFTER_VALUE;
            else if (c == '&') {
                t->ret   = t->state;
                t->state = S_CHARREF;
            } else
                buf_puts(&t->vals, c ? str_n(&ch, 1) : FFFD);
            break;
        }
        case S_VALUE_UNQ:
            q = run_end(p, end, X_UNQ);
            if (q > p) {
                buf_put(&t->vals, p, (size_t)(q - p));
                p = q;
                continue;
            }
            if (c == '>')
                EMIT_AND_RETURN(emit_tag(t));
            if (c == '&') {
                t->ret   = t->state;
                t->state = S_CHARREF;
            } else if (!c)
                buf_puts(&t->vals, FFFD);
            else
                t->state = S_BEFORE_ATTR;
            break;
        case S_AFTER_VALUE:
            if (c == '>')
                EMIT_AND_RETURN(emit_tag(t));
            if (c == '/')
                t->state = S_SELF_CLOSING;
            else if (ch_ws(c))
                t->state = S_BEFORE_ATTR;
            else
                GO(S_BEFORE_ATTR);
            break;
        case S_SELF_CLOSING:
            if (c != '>')
                GO(S_BEFORE_ATTR);
            t->self_closing = true;
            EMIT_AND_RETURN(emit_tag(t));

        case S_BOGUS_COMMENT:
            if (c == '>')
                EMIT_AND_RETURN(emit_comment(t));
            q = p;
            while (q < end && *q && *q != '>' && *q != '\r')
                q++;
            if (q > p) {
                buf_put(&t->data, p, (size_t)(q - p));
                p = q;
                continue;
            }
            buf_puts(&t->data, c ? str_n(&ch, 1) : FFFD);
            break;
        case S_MARKUP_DECL:
            if (!cr && (prefix_step(&t->tmp, c, S("--"), false) ||
                        prefix_step(&t->tmp, c, S("DOCTYPE"), true) ||
                        prefix_step(&t->tmp, c, S("[CDATA["), false))) {
                buf_putc(&t->tmp, ch);
                if (t->tmp.n < 2 || (t->tmp.n < 7 && c != '-'))
                    break;
                t->data.n = 0;
                if (t->tmp.n == 2)
                    t->state = S_COMMENT_START;
                else if (c != '[')
                    t->state = S_DOCTYPE;
                else if (t->sink.in_foreign(t->sink.ud))
                    t->state = S_CDATA;
                else {
                    buf_puts(&t->data, buf_str(&t->tmp));
                    t->state = S_BOGUS_COMMENT;
                }
                break;
            }
            t->data.n = 0;
            buf_puts(&t->data, buf_str(&t->tmp));
            GO(S_BOGUS_COMMENT);
        case S_COMMENT_START:
            if (c == '>')
                EMIT_AND_RETURN(emit_comment(t));
            if (c != '-')
                GO(S_COMMENT);
            t->state = S_COMMENT_START_DASH;
            break;
        case S_COMMENT_START_DASH:
            if (c == '>')
                EMIT_AND_RETURN(emit_comment(t));
            if (c != '-') {
                buf_putc(&t->data, '-');
                GO(S_COMMENT);
            }
            t->state = S_COMMENT_END;
            break;
        case S_COMMENT:
            q = run_end(p, end, X_COMMENT);
            if (q > p) {
                buf_put(&t->data, p, (size_t)(q - p));
                p = q;
                continue;
            }
            if (c == '-') {
                t->state = S_COMMENT_END_DASH;
                break;
            }
            if (c == '<')
                t->state = S_COMMENT_LT;
            buf_puts(&t->data, c ? str_n(&ch, 1) : FFFD);
            break;
        case S_COMMENT_LT:
            if (c != '!' && c != '<')
                GO(S_COMMENT);
            buf_putc(&t->data, ch);
            if (c == '!')
                t->state = S_COMMENT_LT_BANG;
            break;
        case S_COMMENT_LT_BANG:
            if (c != '-')
                GO(S_COMMENT);
            t->state = S_COMMENT_LT_BANG_DASH;
            break;
        case S_COMMENT_LT_BANG_DASH:
            if (c != '-')
                GO(S_COMMENT_END_DASH);
            t->state = S_COMMENT_LT_BANG_DASH2;
            break;
        case S_COMMENT_LT_BANG_DASH2:
            GO(S_COMMENT_END);
        case S_COMMENT_END_DASH:
            if (c != '-') {
                buf_putc(&t->data, '-');
                GO(S_COMMENT);
            }
            t->state = S_COMMENT_END;
            break;
        case S_COMMENT_END:
            if (c == '>')
                EMIT_AND_RETURN(emit_comment(t));
            if (c == '!')
                t->state = S_COMMENT_END_BANG;
            else if (c == '-')
                buf_putc(&t->data, '-');
            else {
                buf_puts(&t->data, S("--"));
                GO(S_COMMENT);
            }
            break;
        case S_COMMENT_END_BANG:
            if (c == '>')
                EMIT_AND_RETURN(emit_comment(t));
            buf_puts(&t->data, S("--!"));
            if (c != '-')
                GO(S_COMMENT);
            t->state = S_COMMENT_END_DASH;
            break;

        case S_DOCTYPE:
            t->state = S_BEFORE_DOCTYPE_NAME;
            if (!ch_ws(c))
                continue;
            break;
        case S_BEFORE_DOCTYPE_NAME:
            if (ch_ws(c))
                break;
            doctype_begin(t);
            if (c == '>') {
                t->force_quirks = true;
                EMIT_AND_RETURN(emit_doctype(t));
            }
            t->has_name = true;
            GO(S_DOCTYPE_NAME);
        case S_DOCTYPE_NAME:
            if (c == '>')
                EMIT_AND_RETURN(emit_doctype(t));
            if (ch_ws(c)) {
                t->tmp.n = 0;
                t->state = S_AFTER_DOCTYPE_NAME;
            } else if (!c)
                buf_puts(&t->name, FFFD);
            else
                buf_putc(&t->name, (char)ch_lower(c));
            break;
        case S_AFTER_DOCTYPE_NAME:
            if (!t->tmp.n && ch_ws(c))
                break;
            if (!t->tmp.n && c == '>')
                EMIT_AND_RETURN(emit_doctype(t));
            if (prefix_step(&t->tmp, c, S("PUBLIC"), true) ||
                prefix_step(&t->tmp, c, S("SYSTEM"), true)) {
                buf_putc(&t->tmp, ch);
                if (t->tmp.n == 6)
                    t->state = ch_lower(c) == 'c' ? S_AFTER_PUBLIC_KW : S_AFTER_SYSTEM_KW;
                break;
            }
            t->force_quirks = true;
            GO(S_BOGUS_DOCTYPE);
        case S_AFTER_PUBLIC_KW:
        case S_BEFORE_PUBLIC:
        case S_AFTER_SYSTEM_KW:
        case S_BEFORE_SYSTEM: {
            bool pub = t->state <= S_BEFORE_PUBLIC;
            if (ch_ws(c)) {
                t->state = pub ? S_BEFORE_PUBLIC : S_BEFORE_SYSTEM;
                break;
            }
            if (c == '"' || c == '\'') {
                t->quote = ch;
                if (pub)
                    t->has_pub = true;
                else
                    t->has_sys = true;
                t->state = pub ? S_PUBLIC : S_SYSTEM;
                break;
            }
            t->force_quirks = true;
            if (c == '>')
                EMIT_AND_RETURN(emit_doctype(t));
            GO(S_BOGUS_DOCTYPE);
        }
        case S_PUBLIC:
        case S_SYSTEM: {
            Buf* id = t->state == S_PUBLIC ? &t->pub : &t->sys;
            if (ch == t->quote) {
                t->state = t->state == S_PUBLIC ? S_AFTER_PUBLIC : S_AFTER_SYSTEM;
                break;
            }
            if (c == '>') {
                t->force_quirks = true;
                EMIT_AND_RETURN(emit_doctype(t));
            }
            buf_puts(id, c ? str_n(&ch, 1) : FFFD);
            break;
        }
        case S_AFTER_PUBLIC:
        case S_BETWEEN_PUBLIC_SYSTEM:
            if (ch_ws(c)) {
                t->state = S_BETWEEN_PUBLIC_SYSTEM;
                break;
            }
            if (c == '>')
                EMIT_AND_RETURN(emit_doctype(t));
            if (c == '"' || c == '\'') {
                t->quote   = ch;
                t->has_sys = true;
                t->state   = S_SYSTEM;
                break;
            }
            t->force_quirks = true;
            GO(S_BOGUS_DOCTYPE);
        case S_AFTER_SYSTEM:
            if (ch_ws(c))
                break;
            GO(S_BOGUS_DOCTYPE);
        case S_BOGUS_DOCTYPE:
            if (c == '>')
                EMIT_AND_RETURN(emit_doctype(t));
            break;

        case S_PI_OPEN:
            if (ch_alpha(c) || c == '_')
                GO(S_PI_TARGET);
            goto pi_to_comment;
        case S_PI_TARGET:
            if (ch_alpha(c) || ch_digit(c) || c == '-' || c == '_') {
                buf_putc(&t->tmp, ch);
                break;
            }
            if (!(ch_ws(c) || c == '?' || c == '>') || str_ieq(buf_str(&t->tmp), S("xml")) ||
                str_ieq(buf_str(&t->tmp), S("xml-stylesheet")))
                goto pi_to_comment;
            t->name.n = t->data.n = 0;
            buf_puts(&t->name, buf_str(&t->tmp));
            GO(S_PI_AFTER_TARGET);
        case S_PI_AFTER_TARGET:
            if (ch_ws(c))
                break;
            GO(S_PI_DATA);
        case S_PI_DATA:
            if (c == '>')
                EMIT_AND_RETURN(emit_pi(t));
            if (c == '?')
                t->state = S_PI_QUESTION;
            else
                buf_puts(&t->data, c ? str_n(&ch, 1) : FFFD);
            break;
        case S_PI_QUESTION:
            if (c == '>')
                EMIT_AND_RETURN(emit_pi(t));
            buf_putc(&t->data, '?');
            GO(S_PI_DATA);
        pi_to_comment:
            t->data.n = 0;
            buf_putc(&t->data, '?');
            buf_puts(&t->data, buf_str(&t->tmp));
            GO(S_BOGUS_COMMENT);

        case S_CHARREF:
            t->tmp.n = 0;
            buf_putc(&t->tmp, '&');
            if (ch_alpha(c) || ch_digit(c)) {
                t->ent_lo   = 0;
                t->ent_hi   = html_entity_count;
                t->ent_best = -1;
                GO(S_NAMED_REF);
            }
            if (c != '#') {
                ref_flush(t);
                continue;
            }
            buf_putc(&t->tmp, '#');
            t->code  = 0;
            t->state = S_NUM_REF;
            break;
        case S_NAMED_REF:
            if (!named_step(t, c)) {
                named_end(t, c);
                continue;
            }
            if (c == ';')
                named_end(t, -1);
            break;
        case S_AMBIGUOUS_AMP:
            GO(t->ret);
        case S_NUM_REF:
            if (c == 'x' || c == 'X') {
                buf_putc(&t->tmp, ch);
                t->state = S_HEX_START;
                break;
            }
            if (ch_digit(c))
                GO(S_DEC);
            ref_flush(t);
            continue;
        case S_HEX_START:
            if (ch_hex(c) >= 0)
                GO(S_HEX);
            ref_flush(t);
            continue;
        case S_HEX:
        case S_DEC: {
            int v = t->state == S_HEX ? ch_hex(c) : ch_digit(c) ? c - '0' : -1;
            if (v >= 0) {
                if (t->code <= 0x10FFFF)
                    t->code = t->code * (t->state == S_HEX ? 16 : 10) + (u32)v;
                break;
            }
            num_end(t);
            if (c != ';')
                continue;
            break;
        }
        }
        p++;
        t->skip_lf = cr;
    }
    t->segs.p[gi].pos = (size_t)(p - base);
#undef GO
#undef EMIT_AND_RETURN
}

/**
 * Set up a tokenizer in the data state with an empty network stream.
 * @param t (Tokenizer*)
 * @param sink (TokSink)
 * @return (void)
 */
void tok_init(Tokenizer* t, TokSink sink) {
    *t = (Tokenizer){.sink = sink, .val_off = SIZE_MAX};
    vec_push(&t->segs, (Segment){0});
}

/**
 * Free all buffers of the tokenizer, but not the tokenizer itself.
 * @param t (Tokenizer*)
 * @return (void)
 */
void tok_free(Tokenizer* t) {
    for (size_t i = 0; i < t->segs.n; i++)
        buf_free(&t->segs.p[i].b);
    vec_free(&t->segs);
    Buf* b[] = {&t->name, &t->tmp, &t->data, &t->vals, &t->pub, &t->sys, &t->late};
    for (size_t i = 0; i < ARRAY_LEN(b); i++)
        buf_free(b[i]);
    vec_free(&t->attrs);
    vec_free(&t->out);
    amap_free(&t->seen);
}

/**
 * Switch the state, for the content of raw text elements.
 * @param t (Tokenizer*)
 * @param s (TokState)
 * @return (void)
 */
void tok_set_text(Tokenizer* t, TokState s) { t->state = s; }

/**
 * Return the 1-based line of the network stream that was reached.
 * @param t (Tokenizer*)
 * @return (u32)
 */
u32 tok_line(Tokenizer* t) {
    const Segment* g = &t->segs.p[0];
    for (; t->counted < g->pos; t->counted++) {
        char c = g->b.p[t->counted];
        if (c == '\n' || (c == '\r' && t->counted + 1 < g->b.n && g->b.p[t->counted + 1] != '\n'))
            t->lines++;
    }
    return t->lines + 1;
}

/**
 * Append input to the network stream; input that arrives while running is kept for later.
 * @param t (Tokenizer*)
 * @param s (Str)
 * @return (void)
 */
void tok_feed(Tokenizer* t, Str s) {
    if (t->depth) {
        buf_puts(&t->late, s);
        return;
    }
    Segment* g = &t->segs.p[0];
    if (g->pos == g->b.n) {
        tok_line(t);
        t->counted = g->pos = g->b.n = 0;
    } else if (g->pos > 1 << 16 && g->pos > g->b.n / 2) {
        tok_line(t);
        t->counted = 0;
        memmove(g->b.p, g->b.p + g->pos, g->b.n - g->pos);
        g->b.n -= g->pos;
        g->pos = 0;
    }
    buf_puts(&g->b, s);
}

/**
 * Tell whether no unread input is left.
 * @param t (const Tokenizer*)
 * @return (bool)
 */
bool tok_at_end(const Tokenizer* t) {
    for (size_t i = 0; i < t->segs.n; i++)
        if (t->segs.p[i].pos < t->segs.p[i].b.n)
            return false;
    return !t->late.n;
}

/**
 * Consume input until stop is set, or input or an open segment runs out.
 * @param t (Tokenizer*)
 * @return (void)
 */
void tok_run(Tokenizer* t) {
    t->depth++;
    while (!t->stop) {
        Segment* g = &vec_last(&t->segs);
        if (g->pos < g->b.n) {
            lex(t);
            continue;
        }
        if (g->open)
            break;
        if (t->segs.n > 1) {
            buf_free(&g->b);
            t->segs.n--;
            continue;
        }
        if (!t->late.n)
            break;
        buf_free(&g->b);
        *g      = (Segment){.b = t->late};
        t->late = (Buf){0};
    }
    t->depth--;
}

/**
 * Finish what is pending as the standard does at the end of input and emit the EOF token.
 * @param t (Tokenizer*)
 * @return (void)
 */
void tok_eof(Tokenizer* t) {
    for (;;) {
        switch (t->state) {
        case S_TAG_OPEN:
        case S_TEXT_LT:
        case S_SCRIPT_ESC_LT:
            emit(t, S("<"));
            break;
        case S_END_TAG_OPEN:
        case S_TEXT_END_OPEN:
            emit(t, S("</"));
            break;
        case S_TEXT_END_NAME:
            emit(t, S("</"));
            emit(t, buf_str(&t->tmp));
            break;
        case S_CDATA_BRACKET:
            emit(t, S("]"));
            break;
        case S_CDATA_END:
            emit(t, S("]]"));
            break;
        case S_MARKUP_DECL:
            t->data.n = 0;
            buf_puts(&t->data, buf_str(&t->tmp));
            emit_comment(t);
            break;
        case S_BOGUS_COMMENT:
        case S_COMMENT_START:
        case S_COMMENT_START_DASH:
        case S_COMMENT:
        case S_COMMENT_LT:
        case S_COMMENT_LT_BANG:
        case S_COMMENT_LT_BANG_DASH:
        case S_COMMENT_LT_BANG_DASH2:
        case S_COMMENT_END_DASH:
        case S_COMMENT_END:
        case S_COMMENT_END_BANG:
            emit_comment(t);
            break;
        case S_DOCTYPE:
        case S_BEFORE_DOCTYPE_NAME:
            doctype_begin(t);
        case S_DOCTYPE_NAME:
        case S_AFTER_DOCTYPE_NAME:
        case S_AFTER_PUBLIC_KW:
        case S_BEFORE_PUBLIC:
        case S_PUBLIC:
        case S_AFTER_PUBLIC:
        case S_BETWEEN_PUBLIC_SYSTEM:
        case S_AFTER_SYSTEM_KW:
        case S_BEFORE_SYSTEM:
        case S_SYSTEM:
        case S_AFTER_SYSTEM:
            t->force_quirks = true;
        case S_BOGUS_DOCTYPE:
            emit_doctype(t);
            break;
        case S_CHARREF:
            t->tmp.n = 0;
            buf_putc(&t->tmp, '&');
        case S_NUM_REF:
        case S_HEX_START:
            ref_flush(t);
            continue;
        case S_NAMED_REF:
            named_end(t, -1);
            continue;
        case S_HEX:
        case S_DEC:
            num_end(t);
            continue;
        default:
            break;
        }
        break;
    }
    t->state = S_DATA;
    t->sink.token(t->sink.ud, &(Token){.type = TK_EOF});
}
