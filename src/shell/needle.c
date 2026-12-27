#include "needle.h"

#define NEEDLE_MS 60.

enum { NEEDLE_TEXT_MAX = 16 << 20 };

/**
 * Return the flags behind an expression.
 * @param s (Str)
 * @param out (int*)
 * @return (bool) false when there is one we do not know
 */
static bool flags_of(Str s, int* out) {
    static const struct {
        char c;
        int flag;
    } known[] = {{'i', RE_ICASE},   {'m', RE_MULTILINE}, {'s', RE_DOTALL},
                 {'u', RE_UNICODE}, {'v', RE_SETS},      {'g', 0}};

    *out = 0;
    for (size_t i = 0; i < s.n; i++) {
        size_t k = 0;
        while (k < ARRAY_LEN(known) && known[k].c != s.p[i])
            k++;
        if (k == ARRAY_LEN(known))
            return false;
        *out |= known[k].flag;
    }
    return true;
}

/**
 * Take in what to look for.
 * @param n (Needle*)
 * @param s (Str)
 * @param with_not (bool)
 * @return (void)
 */
void needle_set(Needle* n, Str s, bool with_not) {
    *n        = (Needle){.other = with_not && s.n && s.p[0] == '!'};
    s         = str_sub(s, n->other, s.n);
    n->text   = str_dupz(s);
    size_t at = s.n;
    int flags;
    while (at > 1 && s.p[at - 1] != '/')
        at--;
    if (at < 3 || s.p[0] != '/' || !flags_of(str_sub(s, at, s.n), &flags))
        return;
    const Str pattern = str_sub(s, 1, at - 1);
    u16* wide         = xreallocarray(NULL, pattern.n + 1, sizeof *wide);
    const char* err;
    n->re    = re_compile(wide, utf8_to_utf16(pattern, wide), flags, &err);
    n->dead  = !n->re;
    n->every = str_find_ch(str_sub(s, at, s.n), 'g') >= 0;
    free(wide);
}

/**
 * Tell whether a needle is in every text.
 * @param n (const Needle*)
 * @return (bool)
 */
bool needle_empty(const Needle* n) { return !n->re && !n->dead && !n->text[0] && !n->other; }

/**
 * Regexp interrupt: stop when the time is over.
 * @param end (void*) const f64*
 * @return (bool)
 */
static bool too_long(void* end) { return now_ms() > *(const f64*)end; }

/**
 * Tell whether a needle is in a text.
 * @param n (Needle*)
 * @param text (Str)
 * @return (bool)
 */
bool needle_in(Needle* n, Str text) {
    if (n->dead)
        return false;
    if (!n->re)
        return (!n->text[0] || str_find(text, str_c(n->text)) >= 0) != n->other;
    if (text.n > NEEDLE_TEXT_MAX)
        return false;
    u16* wide = xreallocarray(NULL, text.n + 1, sizeof *wide);
    i32* caps = xreallocarray(NULL, (size_t)re_ngroups(n->re) * 2, sizeof *caps);
    f64 end   = now_ms() + NEEDLE_MS;
    int hit   = re_exec(n->re, wide, 2, utf8_to_utf16(text, wide), 0, caps, too_long, &end);
    n->dead   = hit < 0;
    free(caps);
    free(wide);
    return hit >= 0 && (hit > 0) != n->other;
}

/**
 * Append the replacement for one match.
 * @param text (const u16*)
 * @param caps (const i32*)
 * @param ngroups (int)
 * @param with (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void put_match(const u16* text, const i32* caps, int ngroups, Str with, Buf* out) {
    for (size_t i = 0; i < with.n; i++) {
        const char next = i + 1 < with.n ? with.p[i + 1] : 0;
        const int group = next == '&' ? 0 : next >= '1' && next <= '9' ? next - '0' : -1;
        if (with.p[i] != '$' || group < 0 || group >= ngroups) {
            buf_putc(out, with.p[i]);
            continue;
        }
        i++;
        if (caps[2 * group] >= 0)
            utf16_to_utf8(text + caps[2 * group], (size_t)(caps[2 * group + 1] - caps[2 * group]),
                          out);
    }
}

/**
 * Replace what an expression matches.
 * @param n (Needle*)
 * @param text (Str)
 * @param with (Str)
 * @param out (Buf*)
 * @return (bool) false when nothing was found
 */
static bool replace_matches(Needle* n, Str text, Str with, Buf* out) {
    u16* wide         = xreallocarray(NULL, text.n + 1, sizeof *wide);
    const size_t len  = utf8_to_utf16(text, wide);
    const int ngroups = re_ngroups(n->re);
    i32* caps         = xreallocarray(NULL, (size_t)ngroups * 2, sizeof *caps);
    f64 end           = now_ms() + NEEDLE_MS;
    size_t from = 0, at = 0;
    bool any = false;
    while (at <= len) {
        const int hit = re_exec(n->re, wide, 2, len, at, caps, too_long, &end);
        n->dead |= hit < 0;
        if (hit <= 0)
            break;
        any = true;
        utf16_to_utf8(wide + from, (size_t)caps[0] - from, out);
        put_match(wide, caps, ngroups, with, out);
        from = (size_t)caps[1];
        at   = !n->every ? len + 1 : caps[1] > caps[0] ? from : from + 1;
    }
    utf16_to_utf8(wide + from, len - from, out);
    free(caps);
    free(wide);
    return any && !n->dead;
}

/**
 * Put a text in place of what a needle finds.
 * @param n (Needle*)
 * @param text (Str)
 * @param with (Str)
 * @param out (Buf*) empty
 * @return (bool)
 */
bool needle_replace(Needle* n, Str text, Str with, Buf* out) {
    if (n->dead || text.n > NEEDLE_TEXT_MAX || (!n->re && !n->text[0]))
        return false;
    if (n->re)
        return replace_matches(n, text, with, out);
    const Str what     = str_c(n->text);
    const ptrdiff_t at = str_find(text, what);
    if (at < 0)
        return false;
    buf_puts(out, str_sub(text, 0, (size_t)at));
    buf_puts(out, with);
    buf_puts(out, str_sub(text, (size_t)at + what.n, text.n));
    return true;
}

/**
 * Free what a needle holds.
 * @param n (Needle*)
 * @return (void)
 */
void needle_free(Needle* n) {
    re_free(n->re);
    free(n->text);
    *n = (Needle){0};
}
