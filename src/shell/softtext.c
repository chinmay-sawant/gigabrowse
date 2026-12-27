#include "softtext.h"
#include "unicode.h"

/**
 * Compare a text with what it was. Text after the caret is not known here, so all that differs is
 * deleted from the end and typed anew.
 * @param was (Str)
 * @param now (Str)
 * @param from (size_t)
 * @param to (size_t)
 * @return (SoftChange)
 */
SoftChange soft_change(Str was, Str now, size_t from, size_t to) {
    SoftChange c = {0};
    c.add = c.mark = S("");
    if (from < to && to == now.n) {
        c.mark = str_sub(now, from, to);
        now    = str_sub(now, 0, from);
    }
    size_t same = 0;
    while (same < was.n && same < now.n) {
        const size_t next = uc_next_grapheme(was, same);
        if (next != uc_next_grapheme(now, same) ||
            memcmp(was.p + same, now.p + same, next - same) != 0)
            break;
        same = next;
    }
    for (size_t at = same; at < was.n; at = uc_next_grapheme(was, at))
        c.drop++;
    c.add = str_sub(now, same, now.n);
    return c;
}
