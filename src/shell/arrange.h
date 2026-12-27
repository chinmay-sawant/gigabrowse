#ifndef SHELL_ARRANGE_H
#define SHELL_ARRANGE_H
#include "shell.h"

typedef struct Tabs {
    VEC(Tab*) v;
} Tabs;

typedef VEC(Win*) Wins;
typedef VEC(int) Ids;

typedef struct RowPage {
    int id;
    Tab* t;
    char *home, *home_title;
} RowPage;

typedef struct Item {
    int folder;
    int up;
    int level;
    int space;
    bool pinned;
    bool on;
    bool shut;
    int live;
    f64 till;
    u64 sync;
    char* name;
    int n, lead;
    int view;
    SplitPlan plan;
    RowPage page[PANE_MAX];
} Item;

typedef struct Order {
    VEC(Item) items;
} Order;

typedef struct Target {
    int space;
    int up;
    int before;
    bool pinned;
} Target;

enum { MOVE_PINNED = 1, MOVE_OTHERS = 2, MOVE_ALL = 3 };

void order_take(Win* w, Order* out);
void order_free(Order* l);
void order_copy(const Order* from, Order* to);
void order_forget(Order* l);
bool order_find(Order* l, Win* w, int but);
int order_index(const Order* l, int folder);
int order_end(const Order* l, int i);
int order_last(const Order* l, int up, int space);
bool order_move(Order* l, Target to, int which);
int order_folder(Order* l, int before, int up, int space, Str name);
bool order_join(Order* l);
void order_part(Order* from, Order* out);
void order_add(Order* l, const Order* part);
void order_drop(Order* l, const Order* gone, const Ids* folders);
void order_folders(const Order* l, Ids* out);
void order_drop_page(Item* x, int k);
void order_strip(Order* l, bool folders);
void order_apply(Win* w, const Order* l);
bool order_empty(const Win* w);
#endif
