#ifndef ENGINE_FAR_SCENE_H
#define ENGINE_FAR_SCENE_H
#include "paint.h"
#include <stdatomic.h>

typedef struct SceneHead {
    _Atomic u32 begun, made;
    _Atomic u32 taken, looks;
    _Atomic u32 parts;
    _Atomic u64 beat_at, beat;
} SceneHead;

typedef struct ScenePart {
    u32 number;
    u32 fresh;
    u32 at, w, h;
    u32 m[6];
    u32 alpha;
    u32 clip[4];
} ScenePart;

typedef struct SceneBody {
    u32 doc;
    u32 x, y;
    u32 top;
    u32 nparts;
    u32 holes;
    ScenePart part[PAINT_PARTS];
} SceneBody;

typedef struct SceneMap {
    u32 slack;
    u64 head, body, sum;
    u64 body_size;
    u64 room, room_px, all;
    u64 holes, under, framed;
} SceneMap;

enum { SCENE_HEAD = 256 };

#define SCENE_BIG (32ull << 20)
#define SCENE_ROOM (64ull << 20)
#define SCENE_MOST (1ull << 31)
#define SCENE_HOLES (64u << 10)
#define SCENE_VIEWS 8

/**
 * Lay out the memory for a view.
 * @param w (u32) px, 16384 at most
 * @param h (u32)
 * @return (SceneMap)
 */
static inline SceneMap scene_map(u32 w, u32 h) {
    const u64 px = (u64)w * h, page = 1 << 14;
    SceneMap m  = {.slack = px <= SCENE_BIG ? h : 0, .room_px = MIN(px * SCENE_VIEWS, SCENE_ROOM)};
    m.head      = ((u64)(h + m.slack) * w * 4 + page - 1) / page * page;
    m.body      = m.head + SCENE_HEAD;
    m.body_size = sizeof(SceneBody) + canvas_sum_room((int)w, (int)h);
    m.sum       = m.body + sizeof(SceneBody);
    m.room      = (m.body + m.body_size + page - 1) / page * page;
    m.all       = m.room + m.room_px * 4;
    m.holes     = (m.all + page - 1) / page * page;
    m.under     = m.holes + SCENE_HOLES;
    m.framed    = m.under + px * 4;
    return m;
}
#endif
