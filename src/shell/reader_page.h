#ifndef SHELL_READER_PAGE_H
#define SHELL_READER_PAGE_H
#include "article.h"

#define SIZES 6
#define SIZE_0 15
#define SIZE_1 17
#define SIZE_2 19
#define SIZE_3 21
#define SIZE_4 24
#define SIZE_5 28

typedef struct ReaderPage {
    Page* under;
    Page* page;
    Document* doc;
    ArtPairs pairs;
    f32 y0;
    char look[40];
    bool made;
    bool part;
} ReaderPage;

bool reader_page_open(ReaderPage* r);
bool reader_page_build(ReaderPage* r, Page* pg, Document* d);
bool reader_page_follow(const ReaderPage* r, Str url, Buf* go);
void reader_page_look(ReaderPage* r, Str look);
void reader_page_back(ReaderPage* r);

void reader_far_phase(Browser* b, Page* p, DocPhase phase, u32 doc);
f64 reader_far_pump(f64 now);
ReaderGot reader_far_do(Page* p, Page* under, ReaderDo what, Str look);
bool reader_far_build(Page* p, Document* d);
bool reader_far_follow(Page* p, Str url, Buf* go);
void reader_far_gone(Page* p);
#endif
