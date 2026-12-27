#ifndef WEB_GEOMETRY_H
#define WEB_GEOMETRY_H
#include "internal.h"

typedef struct GeoObj {
    WebObj o;
    f64 v[16];
    bool flat;
    bool frozen;
    JSValue owner;
    void (*changed)(struct GeoObj* g);
} GeoObj;

GeoObj* web_geo_new(Web* w, WebIfaceId id, const f64* v);
JSValue web_rect_js(Web* w, f64 x, f64 y, f64 width, f64 height);
JSValue web_point_js(Web* w, f64 x, f64 y);
JSValue web_matrix_js(Web* w, Mat m);
JSValue web_rect_list(Web* w, const Rect* r, u32 n);
#endif
