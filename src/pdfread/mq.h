#ifndef PDF_MQ_H
#define PDF_MQ_H
#include "base.h"

typedef struct Mq {
    const u8 *p, *end;
    u32 c, a;
    int ct;
    u32 over;
} Mq;

typedef struct MqState {
    u16 qe;
    u8 nmps, nlps, flip;
} MqState;

extern const MqState mq_states[47];

typedef u8 MqCx;

/**
 * Bring in the next byte; ones follow the end and a marker.
 * @param m (Mq*)
 * @return (void)
 */
static inline void mq_byte(Mq* m) {
    if (m->p < m->end && *m->p == 0xFF) {
        if (m->p + 1 >= m->end || m->p[1] > 0x8F) {
            m->over++;
            m->c += 0xFF00;
            m->ct = 8;
        } else {
            m->p++;
            m->c += (u32)*m->p << 9;
            m->ct = 7;
        }
    } else {
        if (m->p == m->end)
            m->over++;
        else
            m->p++;
        m->c += m->p < m->end ? (u32)*m->p << 8 : 0xFF00;
        m->ct = 8;
    }
}

/**
 * Start decoding n bytes at p.
 * @param m (Mq*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (void)
 */
static inline void mq_init(Mq* m, const u8* p, size_t n) {
    *m   = (Mq){.p = p, .end = p + n};
    m->c = (n ? *p : 0xFFu) << 16;
    mq_byte(m);
    m->c <<= 7;
    m->ct -= 7;
    m->a = 0x8000;
}

/**
 * Decode one bit in a context.
 * @param m (Mq*)
 * @param cx (MqCx*)
 * @return (int)
 */
static inline int mq_bit(Mq* m, MqCx* cx) {
    const MqState* s = &mq_states[*cx >> 1];
    int bit          = *cx & 1;
    m->a -= s->qe;
    if ((m->c >> 16) >= s->qe) {
        m->c -= (u32)s->qe << 16;
        if (m->a & 0x8000)
            return bit;
        if (m->a < s->qe) {
            bit ^= 1;
            *cx = (MqCx)(s->nlps << 1 | ((*cx & 1) ^ s->flip));
        } else
            *cx = (MqCx)(s->nmps << 1 | (*cx & 1));
    } else {
        if (m->a < s->qe)
            *cx = (MqCx)(s->nmps << 1 | (*cx & 1));
        else {
            bit ^= 1;
            *cx = (MqCx)(s->nlps << 1 | ((*cx & 1) ^ s->flip));
        }
        m->a = s->qe;
    }
    do {
        if (!m->ct)
            mq_byte(m);
        m->a <<= 1;
        m->c <<= 1;
        m->ct--;
    } while (!(m->a & 0x8000));
    return bit;
}
#endif
