#include "internal.h"
#include <math.h>

enum { RATE_MORE, RATE_HOLD, RATE_LESS, POINTS = 20 };

#define RATE_MIN 50e3
#define RATE_MAX 8e6
#define BURST_MS 5.
#define FORGET_MS 10000.

/**
 * Begin.
 * @param r (Rate*)
 * @param start (f64) bits a second
 * @return (void)
 */
void rate_init(Rate* r, f64 start) {
    memset(r, 0, sizeof *r);
    r->target     = start;
    r->threshold  = 12.5;
    r->first_sent = r->before_sent = NAN;
}

/**
 * Note a packet that goes out.
 * @param r (Rate*)
 * @param seq (u16) transport-wide
 * @param bytes (int)
 * @param now (f64)
 * @return (void)
 */
void rate_sent(Rate* r, u16 seq, int bytes, f64 now) {
    r->log[seq % ARRAY_LEN(r->log)] = (RateLog){now, bytes, true, seq};
}

/**
 * Return the slope of the delays.
 * @param r (const Rate*)
 * @return (f64)
 */
static f64 slope(const Rate* r) {
    f64 mx = 0, my = 0, a = 0, b = 0;
    for (int i = 0; i < r->points; i++) {
        mx += r->x[i] / r->points;
        my += r->y[i] / r->points;
    }
    for (int i = 0; i < r->points; i++) {
        a += (r->x[i] - mx) * (r->y[i] - my);
        b += (r->x[i] - mx) * (r->x[i] - mx);
    }
    return b > 0 ? a / b : 0;
}

/**
 * Learn from a group of packets that is complete.
 * @param r (Rate*)
 * @param now (f64)
 * @return (void)
 */
static void group_over(Rate* r, f64 now) {
    if (!isnan(r->before_sent)) {
        const f64 d = (r->last_at - r->before_at) - (r->last_sent - r->before_sent);
        r->sum += d;
        r->smooth = r->smooth * .9 + r->sum * .1;
        if (r->points == POINTS) {
            memmove(r->x, r->x + 1, (POINTS - 1) * sizeof *r->x);
            memmove(r->y, r->y + 1, (POINTS - 1) * sizeof *r->y);
            r->points--;
        }
        r->x[r->points]   = r->last_at;
        r->y[r->points++] = r->smooth;
        const f64 trend   = r->points < POINTS ? 0 : slope(r) * 60 * 4;
        const f64 step    = MIN(now - r->updated, 100);
        if (trend > r->threshold) {
            if (!r->over_since)
                r->over_since = r->last_at;
            r->over++;
            if (r->last_at - r->over_since >= 10 && r->over > 1 && trend >= r->trend)
                r->state = RATE_LESS;
        } else {
            r->over_since = 0;
            r->over       = 0;
            r->state      = trend < -r->threshold ? RATE_HOLD : RATE_MORE;
        }
        if (fabs(trend) < r->threshold + 15)
            r->threshold = CLAMP(r->threshold + (fabs(trend) < r->threshold ? .039 : .0087) * step *
                                                    (fabs(trend) - r->threshold),
                                 6, 600);
        r->trend   = trend;
        r->updated = now;
    }
    r->before_sent = r->last_sent;
    r->before_at   = r->last_at;
}

/**
 * Tell whether a packet belongs to the group at hand: it was sent with it, or something on the way
 * held both back and let them go at once, which says nothing about how much fits.
 * @param r (const Rate*)
 * @param sent (f64)
 * @param at (f64)
 * @return (bool)
 */
static bool together(const Rate* r, f64 sent, f64 at) {
    if (sent - r->first_sent <= BURST_MS)
        return true;
    const f64 gap = at - r->last_at;
    return gap <= BURST_MS && gap < sent - r->last_sent && at - r->first_at < 100;
}

/**
 * Learn what became of a packet.
 * @param r (Rate*)
 * @param seq (u16)
 * @param at (f64) ms by the clock of the other end; NAN: it is lost
 * @param now (f64)
 * @return (void)
 */
void rate_arrived(Rate* r, u16 seq, f64 at, f64 now) {
    RateLog* l = &r->log[seq % ARRAY_LEN(r->log)];
    if (!l->used || l->seq != seq)
        return;
    if (isnan(at)) {
        r->lost++;
        return;
    }
    l->used = false;
    r->got++;
    r->window_bytes += l->bytes;
    if (isnan(r->first_sent)) {
        r->first_sent = r->last_sent = l->sent;
        r->first_at = r->last_at = at;
        return;
    }
    if (l->sent < r->first_sent)
        return;
    if (!together(r, l->sent, at)) {
        group_over(r, now);
        r->first_sent = l->sent;
        r->first_at   = at;
        r->last_sent = r->last_at = 0;
    }
    r->last_sent = MAX(r->last_sent, l->sent);
    r->last_at   = MAX(r->last_at, at);
}

/**
 * Keep the rate within its bounds.
 * @param r (Rate*)
 * @return (void)
 */
static void bound(Rate* r) {
    r->target = CLAMP(r->target, RATE_MIN, RATE_MAX);
    if (r->limit > 0)
        r->target = MIN(r->target, MAX(r->limit, RATE_MIN));
}

/**
 * Change the rate after a report.
 * @param r (Rate*)
 * @param now (f64)
 * @return (void)
 */
void rate_step(Rate* r, f64 now) {
    if (!r->window_from)
        r->window_from = now;
    const f64 span = now - r->window_from;
    if (span < 200)
        return;
    const f64 came  = r->window_bytes * 8000 / span;
    r->arrives      = r->arrives > 0 ? r->arrives * .5 + came * .5 : came;
    r->window_bytes = 0;
    r->window_from  = now;
    const int all   = r->got + r->lost;
    if (all >= 20) {
        rate_loss(r, (f64)r->lost / all, now);
        r->got = r->lost = 0;
    }
    if (r->state == RATE_LESS) {
        const bool full = r->arrives > r->target * .6;
        r->near         = full ? r->arrives : 0;
        r->near_at      = now;
        r->target       = MIN(r->target, full ? r->arrives * .85 : r->target * .75);
        r->state        = RATE_HOLD;
        r->points       = 0;
        r->sum = r->smooth = 0;
    } else if (r->state == RATE_MORE) {
        const bool close = r->near > 0 && fabs(r->arrives - r->near) < r->near * .15;
        const f64 more   = close ? 12000 * span / 200
                                 : r->target * (pow(r->near > 0 ? 1.08 : 1.6, span / 1000) - 1);
        if (r->target < r->arrives * 1.5 + 10000)
            r->target += MAX(more, 1000);
        if (r->near > 0 && (r->arrives > r->near * 1.3 || now - r->near_at > FORGET_MS))
            r->near = 0;
    }
    bound(r);
}

/**
 * Heed how much is lost: over a tenth is too much, under a fiftieth nothing.
 * @param r (Rate*)
 * @param lost (f64) 0 to 1
 * @param now (f64)
 * @return (void)
 */
void rate_loss(Rate* r, f64 lost, f64 now) {
    if (lost > .1 && now - r->loss_at > 300) {
        r->target *= 1 - .5 * lost;
        r->loss_at = now;
    } else if (lost < .02 && r->state == RATE_MORE && !r->got)
        r->target *= 1.05;
    bound(r);
}
