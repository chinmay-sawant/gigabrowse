#ifndef WEBAX_COCOA_H
#define WEBAX_COCOA_H
#include "shell.h"
#include "objc.h"

typedef struct WebTree WebTree;
WebTree* web_tree_new(Win* w);
void web_tree_free(WebTree* t);
id web_tree_kids(WebTree* t);
id web_tree_at(WebTree* t, CGPoint screen);
id web_tree_focused(WebTree* t);
void web_tree_stale(WebTree* t);
f64 web_tree_watch(WebTree* t);
void web_area_methods(Class x, WebTree* (*tree_of)(id area));
void web_item_class(void);
id plat_web_area(Win* w);
WebTree* plat_web_tree(Win* w);
#endif
