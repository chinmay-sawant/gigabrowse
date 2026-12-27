#ifndef SHELL_AUTOFILL_H
#define SHELL_AUTOFILL_H
#include "vault.h"

typedef enum {
    SET_GIVEN,
    SET_FAMILY,
    SET_COMPANY,
    SET_LINE1,
    SET_LINE2,
    SET_ZIP,
    SET_CITY,
    SET_REGION,
    SET_COUNTRY,
    SET_TEL,
    SET_EMAIL,
    SET_NUMBER,
    SET_HOLDER,
    SET_MONTH,
    SET_YEAR,
    SET__N
} SetPart;

#define SET_CARD SET_NUMBER

typedef struct FillSet {
    u32 id;
    bool card;
    char* f[SET__N];
    const char* brand;
} FillSet;

typedef struct FillDraft {
    Str f[SET__N];
    Arena a;
} FillDraft;

void fills_open(const Profile* p);
void fills_close(void);
size_t fills_count(bool card);
const FillSet* fills_at(bool card, size_t i);
const FillSet* fills_find(u32 id);
u32 fills_gen(void);
SecretState fills_state(void);
void fills_retry(void);
u32 fills_put(u32 id, bool card, const Str f[SET__N]);
bool fills_remove(u32 id);
bool fills_undo(void);
void fills_used(u32 id);
bool fills_number(u32 id, Buf* out);

bool card_valid(Str digits);
Str card_brand(Str digits);
void fill_values(const FillSet* s, Str number, Arena* a, Str out[FILL__N]);
bool fill_draft(const FillSent* s, FillDraft* out);
void fill_draft_free(FillDraft* d);
const char* keep_question(bool card, bool known);
void fill_title(const FillSet* s, Buf* out);
void fill_detail(const FillSet* s, u32 kinds, FillKind but, Buf* out);
bool fill_is_news(const FillDraft* d, bool card, u32* old);

typedef struct FillOffer {
    bool card;
    u32 known;
    FillDraft d;
    f64 at;
} FillOffer;

void fill_sent(void* ud, const FillSent* s);
bool fill_look(Win* w, bool typing);
void fill_frame(Win* w);
void fill_drop(Tab* t);
const FillOffer* fill_offer(const Win* w);
void fill_press(Win* w, int control);
void fill_layout(Win* w, LoginCard* c);
void fill_name(const Win* w, int control, Buf* out);
void fill_paint(Win* w, Canvas* c, const Theme* t);

void page_autofill(Str query, struct Doc* o);
void autofill_settings(const Profile* p, struct Doc* o);
void autofill_set(Profile* p, const struct Query* q);
#endif
