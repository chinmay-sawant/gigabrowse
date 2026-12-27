#ifndef SHELL_SPLIT_H
#define SHELL_SPLIT_H
#include "base.h"
#include "gfx.h"

#define PANE_MAX 4

typedef enum { EDGE_LEFT, EDGE_RIGHT, EDGE_TOP, EDGE_BOTTOM } PaneEdge;

typedef struct SplitLine {
    bool down;
    u8 n;
    u8 part[PANE_MAX];
    f32 share[PANE_MAX];
} SplitLine;

typedef struct SplitPlan {
    u8 panes, lines;
    SplitLine line[PANE_MAX - 1];
} SplitPlan;

typedef struct SplitBar {
    Rect r, around;
    bool down;
    u8 line, after;
} SplitBar;

typedef struct SplitPlaces {
    Rect pane[PANE_MAX];
    SplitBar bar[PANE_MAX - 1];
    int npanes, nbars;
} SplitPlaces;

typedef struct SplitRoom {
    f32 gap, min_w, min_h;
} SplitRoom;

SplitPlan split_plan(int panes);
int split_insert(SplitPlan* p, int beside, PaneEdge edge);
void split_remove(SplitPlan* p, int pane);
void split_place(const SplitPlan* p, Rect area, SplitRoom room, SplitPlaces* out);
void split_move(SplitPlan* p, Rect area, SplitRoom room, int bar, f32 to);
void split_even(SplitPlan* p, int line);
void split_turn(SplitPlan* p);
void split_write(const SplitPlan* p, Buf* out);
bool split_read(Str s, int panes, SplitPlan* out);
#endif
