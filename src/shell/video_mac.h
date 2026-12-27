#ifndef SHELL_VIDEO_MAC_H
#define SHELL_VIDEO_MAC_H
#include "shell.h"
#include "objc.h"
#include "media.h"

typedef struct VideoLayer {
    id layer;
    Rect at;
    MediaFrame *f, *before;
} VideoLayer;

typedef struct VideoLayers {
    VEC(VideoLayer) v;
} VideoLayers;

void video_layer_picture(id layer, const MediaFrame* f);
void video_layers_show(VideoLayers* s, id parent, id face, const PageVideo* v, int n, f32 dpr);
void video_layers_draw(const VideoLayers* s, Canvas* c, f32 x, f32 y);
#endif
