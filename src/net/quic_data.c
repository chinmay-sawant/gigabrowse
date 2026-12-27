#include "quic.h"

/**
 * Add the numbers from lo up to but not including hi.
 * @param r (QRanges*)
 * @param lo (u64)
 * @param hi (u64)
 * @return (void)
 */
void ranges_add(QRanges* r, u64 lo, u64 hi) {
    if (lo >= hi)
        return;
    size_t i = r->n;
    while (i > 0 && r->p[i - 1].hi >= lo)
        i--;
    size_t end = i;
    for (; end < r->n && r->p[end].lo <= hi; end++) {
        lo = MIN(lo, r->p[end].lo);
        hi = MAX(hi, r->p[end].hi);
    }
    if (end == i) {
        vec_insert(r, i, (QRange){lo, hi});
        return;
    }
    r->p[i] = (QRange){lo, hi};
    memmove(r->p + i + 1, r->p + end, (r->n - end) * sizeof *r->p);
    r->n -= end - i - 1;
}

/**
 * Take the numbers from lo up to but not including hi out.
 * @param r (QRanges*)
 * @param lo (u64)
 * @param hi (u64)
 * @return (void)
 */
void ranges_cut(QRanges* r, u64 lo, u64 hi) {
    for (size_t i = r->n; i-- > 0 && r->p[i].hi > lo;) {
        QRange old = r->p[i];
        if (old.lo >= hi)
            continue;
        bool before = old.lo<lo, after = old.hi> hi;
        if (before)
            r->p[i].hi = lo;
        if (before && after)
            vec_insert(r, i + 1, (QRange){hi, old.hi});
        else if (after)
            r->p[i].lo = hi;
        else if (!before)
            vec_remove(r, i);
    }
}

/**
 * Tell whether a number is in one of the ranges.
 * @param r (const QRanges*)
 * @param v (u64)
 * @return (bool)
 */
bool ranges_has(const QRanges* r, u64 v) {
    for (size_t i = r->n; i-- > 0 && r->p[i].hi > v;)
        if (r->p[i].lo <= v)
            return true;
    return false;
}

/**
 * Tell whether qout_take has something to give.
 * @param o (const QOut*)
 * @param limit (u64)
 * @return (bool)
 */
bool qout_pending(const QOut* o, u64 limit) {
    u64 end = o->base + o->b.n;
    return o->lost.n || (o->next < end && o->next < limit) ||
           (o->fin && !o->fin_sent && o->next == end);
}

/**
 * Take the next piece to send: first what was lost, then what is new.
 * @param o (QOut*)
 * @param max (size_t) bytes at most
 * @param limit (u64) offset that new bytes may not pass
 * @param off (u64*)
 * @param data (Str*) borrowed until the next change of o
 * @param fin (bool*) this is the end
 * @return (bool)
 */
bool qout_take(QOut* o, size_t max, u64 limit, u64* off, Str* data, bool* fin) {
    u64 end = o->base + o->b.n, hi;
    if (!qout_pending(o, limit))
        return false;
    if (o->lost.n) {
        if (!max)
            return false;
        *off = o->lost.p[0].lo;
        hi   = MIN(o->lost.p[0].hi, *off + max);
        ranges_cut(&o->lost, *off, hi);
    } else {
        *off = o->next;
        hi   = MIN(MIN(end, MAX(limit, o->next)), o->next + max);
        if (hi == o->next && !(o->fin && hi == end))
            return false;
        o->next = hi;
    }
    *data = str_n(o->b.p + (*off - o->base), (size_t)(hi - *off));
    *fin  = o->fin && hi == end;
    o->fin_sent |= *fin;
    return true;
}

/**
 * Note that a piece did not arrive, so that it is sent again.
 * @param o (QOut*)
 * @param off (u64)
 * @param n (u64)
 * @param fin (bool)
 * @return (void)
 */
void qout_lost(QOut* o, u64 off, u64 n, bool fin) {
    u64 lo = MAX(off, o->base);
    ranges_add(&o->lost, lo, off + n);
    for (size_t i = 0; i < o->acked.n; i++)
        ranges_cut(&o->lost, o->acked.p[i].lo, o->acked.p[i].hi);
    if (fin && !o->fin_acked)
        o->fin_sent = false;
}

/**
 * Note that a piece has arrived, and let go of all that lies before the first gap.
 * @param o (QOut*)
 * @param off (u64)
 * @param n (u64)
 * @param fin (bool)
 * @return (void)
 */
void qout_acked(QOut* o, u64 off, u64 n, bool fin) {
    ranges_cut(&o->lost, off, off + n);
    ranges_add(&o->acked, MAX(off, o->base), off + n);
    o->fin_acked |= fin;
    o->fin_sent |= fin;
    if (!o->acked.n || o->acked.p[0].lo > o->base)
        return;
    size_t done = (size_t)(o->acked.p[0].hi - o->base);
    if (done < o->b.n && done < 65536)
        return;
    memmove(o->b.p, o->b.p + done, o->b.n - done);
    o->b.n -= done;
    o->base += done;
    vec_remove(&o->acked, 0);
}

/**
 * Free what o holds.
 * @param o (QOut*)
 * @return (void)
 */
void qout_free(QOut* o) {
    buf_free(&o->b);
    vec_free(&o->lost);
    vec_free(&o->acked);
}

/**
 * Keep a piece that came in; what was there before wins where they overlap.
 * @param in (QIn*)
 * @param off (u64)
 * @param data (Str) copied
 * @return (bool) false when there are too many pieces with holes between them
 */
bool qin_put(QIn* in, u64 off, Str data) {
    u64 end  = off + data.n;
    in->high = MAX(in->high, end);
    if (off < in->off) {
        data = str_sub(data, (size_t)MIN(in->off - off, (u64)data.n), data.n);
        off  = in->off;
    }
    size_t i = in->segs.n;
    while (i > 0 && in->segs.p[i - 1].off > off)
        i--;
    if (i > 0) {
        const QSeg* before = &in->segs.p[i - 1];
        u64 till           = before->off + before->data.n;
        if (till > off) {
            data = str_sub(data, (size_t)MIN(till - off, (u64)data.n), data.n);
            off  = till;
        }
    }
    while (data.n) {
        const QSeg* after = i < in->segs.n ? &in->segs.p[i] : NULL;
        u64 room          = after ? after->off - off : data.n;
        size_t n          = (size_t)MIN((u64)data.n, room);
        if (n) {
            if (in->segs.n >= QIN_MAX_SEGS)
                return false;
            vec_insert(&in->segs, i, (QSeg){off, str_own(str_sub(data, 0, n))});
            i++;
        }
        if (n == data.n)
            break;
        size_t skip = (size_t)MIN(room + in->segs.p[i].data.n, (u64)data.n);
        data        = str_sub(data, skip, data.n);
        off += skip;
        i++;
    }
    return true;
}

/**
 * Take the next piece in order.
 * @param in (QIn*)
 * @param data (Str*) the caller frees it with str_free
 * @return (bool) false when it has not come yet
 */
bool qin_next(QIn* in, Str* data) {
    if (!in->segs.n || in->segs.p[0].off != in->off)
        return false;
    *data = in->segs.p[0].data;
    in->off += data->n;
    vec_remove(&in->segs, 0);
    return true;
}

/**
 * Free what in holds.
 * @param in (QIn*)
 * @return (void)
 */
void qin_free(QIn* in) {
    for (size_t i = 0; i < in->segs.n; i++)
        str_free(&in->segs.p[i].data);
    vec_free(&in->segs);
}
