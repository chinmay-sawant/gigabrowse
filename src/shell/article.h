#ifndef SHELL_ARTICLE_H
#define SHELL_ARTICLE_H
#include "engine.h"

#define ART_ELEMENTS 150000

typedef struct ArtNode {
    Element* e;
    u32 end;
    i32 up;
    u32 text;
    u32 link;
    u32 good;
    u32 longs, pics;
    u8 hint;
    bool skip, inl;
    bool blocks;
    bool away;
    bool formula;
} ArtNode;

typedef struct ArtScan {
    VEC(ArtNode) v;
    Str base;
    int root;
    bool as_text;
    bool (*hides)(const Element* e);
} ArtScan;

typedef struct ArtPair {
    Node* from;
    Element* to;
} ArtPair;

typedef VEC(ArtPair) ArtPairs;

typedef struct ArtInfo {
    Buf title, byline, date, site, lead;
    int lead_w, lead_h;
} ArtInfo;

void art_scan(ArtScan* s, Document* d);
void art_scan_free(ArtScan* s);
bool art_is_article(const ArtScan* s);
bool art_worth(const ArtScan* s);
bool art_words(Element* e, const char* const* words);
bool art_pic_size(Element* img, int* w, int* h);
bool art_in_line(const Element* e);
void art_info(const ArtScan* s, Document* d, ArtInfo* out);
void art_info_free(ArtInfo* i);
bool art_same_title(Str a, Str b);
Str art_pic_url(Element* img, Str base, Arena* a);
bool art_is_formula(const Element* e);
Element* art_formula(Document* d, Element* e);
bool art_tex(Element* e, bool* block, Buf* out);
Str art_language(const Element* pre);
Element* art_mathml(Document* d, Element* math);
void art_copy(const ArtScan* s, const ArtInfo* info, Element* into, ArtPairs* pairs);
void art_pairs_free(ArtPairs* p);
#endif
