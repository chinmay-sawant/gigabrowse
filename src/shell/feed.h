#ifndef SHELL_FEED_H
#define SHELL_FEED_H
#include "base.h"

#define FEED_BYTES ((size_t)2 << 20)
#define FEED_ITEMS 2000
#define FEED_LINKS 8

typedef struct FeedItem {
    u64 key;
    char *url, *title;
    f64 when;
    int order;
} FeedItem;

typedef struct FeedLink {
    char *url, *title;
} FeedLink;

typedef enum { FEED_NONE, FEED_OK, FEED_PAGE } FeedKind;

typedef struct Feed {
    char* title;
    VEC(FeedItem) items;
    VEC(FeedLink) links;
} Feed;

FeedKind feed_parse(Str bytes, bool cut, Str content_type, Str url, f64 now, Feed* out);
void feed_free(Feed* f);
void feed_add_link(Feed* f, Str url, Str title);
bool feed_type(Str mime);

typedef enum { MARK_END, MARK_TEXT, MARK_RAW, MARK_OPEN, MARK_CLOSE } MarkKind;

typedef struct Mark {
    MarkKind kind;
    Str s;
    Str attrs;
    bool shut;
} Mark;

Mark mark_next(Str* rest);
bool mark_attr(const Mark* m, const char* name, Buf* out);
void text_unescape(Str s, Buf* out);
void text_plain(Str s, bool html, Buf* out);
f64 text_date(Str s);
bool text_address(Str s, Str base, bool inside, Buf* out);
#endif
