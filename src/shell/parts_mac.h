#ifndef SHELL_PARTS_MAC_H
#define SHELL_PARTS_MAC_H
#include "shell.h"
#include "objc.h"
#include "media.h"

typedef struct PartLayer {
    id clip, layer;
    PagePart part;
} PartLayer;

typedef struct PartLayers {
    VEC(PartLayer) v;
    f64 h, dpr;
} PartLayers;

id mac_surface(int w, int h);
const PartHost* part_layers_host(void);
void part_layers_show(PartLayers* s, id parent, f64 h, const PagePart* v, int n, f32 dpr);
void part_layers_draw(const PartLayers* s, Canvas* c, f32 x, f32 y);
#endif
