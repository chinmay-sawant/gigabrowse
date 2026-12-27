#include "internal.h"

typedef struct WireHead {
    i32 w, h, ox, oy;
    u32 whole;
} WireHead;

enum { WHOLE_MAX = 256, TILES_AT = sizeof(WireHead) + 4 + WHOLE_MAX * sizeof(Rect) };

#define FAR_AWAY (1 << 28)

/**
 * Return the room that a note takes for a target of a size, wherever that lies.
 * @param w (int)
 * @param h (int)
 * @return (size_t)
 */
size_t canvas_sum_room(int w, int h) {
    return TILES_AT + ((size_t)w / SUM_TILE + 2) * ((size_t)h / SUM_TILE + 2) * sizeof(u64);
}

/**
 * Write a note.
 * @param s (const CanvasSum*) or NULL: nothing is known
 * @param to (u8*) canvas_sum_room() bytes, aligned to 8
 * @return (void)
 */
void canvas_sum_write(const CanvasSum* s, u8* to) {
    WireHead head = {0};
    if (s && s->whole.n <= WHOLE_MAX && abs(s->ox) < FAR_AWAY && abs(s->oy) < FAR_AWAY)
        head = (WireHead){s->w, s->h, s->ox, s->oy, (u32)s->whole.n};
    memcpy(to, &head, sizeof head);
    if (!head.w)
        return;
    memcpy(to + sizeof head + 4, s->whole.p, s->whole.n * sizeof(Rect));
    memcpy(to + TILES_AT, s->tiles, (size_t)s->nx * (size_t)s->ny * sizeof *s->tiles);
}

/**
 * Read a note that another process has written. Its checksums are mixed with a number which that
 * process does not know, or it could pass its picture off for that of somebody else.
 * @param s (CanvasSum*) knows nothing afterwards when the other one does not, or on failure
 * @param from (const u8*) canvas_sum_room() bytes that nobody can change meanwhile
 * @param w (int) of the target
 * @param h (int)
 * @param salt (u64)
 * @return (bool) false: no honest process writes this
 */
bool canvas_sum_read(CanvasSum* s, const u8* from, int w, int h, u64 salt) {
    WireHead head;
    memcpy(&head, from, sizeof head);
    s->w = 0;
    if (!head.w)
        return true;
    if (head.w != w || head.h != h || head.whole > WHOLE_MAX || head.ox <= -FAR_AWAY ||
        head.ox >= FAR_AWAY || head.oy <= -FAR_AWAY || head.oy >= FAR_AWAY)
        return false;
    s->whole.n = 0;
    for (u32 i = 0; i < head.whole; i++) {
        Rect r;
        memcpy(&r, from + sizeof head + 4 + i * sizeof r, sizeof r);
        if (!(r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0 && r.x + r.w <= (f32)w &&
              r.y + r.h <= (f32)h))
            return false;
        vec_push(&s->whole, r);
    }
    sum_size(s, w, h, head.ox, head.oy);
    memcpy(s->tiles, from + TILES_AT, (size_t)s->nx * (size_t)s->ny * sizeof *s->tiles);
    for (int i = 0; i < s->nx * s->ny; i++)
        s->tiles[i] = sum_mix(salt, s->tiles[i]);
    return true;
}
