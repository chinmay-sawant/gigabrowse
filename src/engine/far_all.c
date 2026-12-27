#include "far.h"
#include "far_media.h"

enum { TICKET_FRAME = 1u << 31, TICKET_BITS = 16, NUMBER_BITS = 15 };

/**
 * Send a call to a page.
 * @param f (Far*)
 * @param ud (void*) FmCall
 * @return (bool)
 */
static bool post_one(Far* f, void* ud) {
    if (!f->leaving)
        far_post(f, *(const FmCall*)ud);
    return true;
}

/**
 * Have all pages of a tab do something, and wait for none.
 * @param top (Page*)
 * @param q (FmCall)
 * @return (void)
 */
void far_post_all(Page* top, FmCall q) { far_each(top, post_one, &q); }

/**
 * Return the number that the host knows a question of a page by. Renderers count for themselves, so
 * those of frames get another one.
 * @param f (const Far*)
 * @param ticket (u32)
 * @return (u32)
 */
u32 far_ticket(const Far* f, u32 ticket) {
    if (!far_up(f))
        return ticket & ~TICKET_FRAME;
    return TICKET_FRAME | (f->number & ((1u << NUMBER_BITS) - 1)) << TICKET_BITS |
           (ticket & ((1u << TICKET_BITS) - 1));
}

typedef struct Answer {
    u32 ticket, granted;
} Answer;

/**
 * Bring an answer to the page that has asked.
 * @param f (Far*)
 * @param ud (void*) Answer
 * @return (bool) false: this one has
 */
static bool answer_one(Far* f, void* ud) {
    const Answer* a = ud;
    const u32 own   = a->ticket & TICKET_FRAME ? a->ticket & ((1u << TICKET_BITS) - 1) : a->ticket;
    if (far_ticket(f, own) != a->ticket)
        return true;
    if (a->granted & PERM_BIT(PERM_DIRECT))
        far_media_calls(f->pr->media);
    far_post(f, (FmCall){.what = FAR_ANSWERED, .a = own, .b = a->granted});
    return false;
}

/**
 * page_answer of a tab that is far.
 * @param top (Page*)
 * @param ticket (u32)
 * @param granted (u32)
 * @return (void)
 */
void far_answer(Page* top, u32 ticket, u32 granted) {
    far_each(top, answer_one, &(Answer){ticket, granted});
}

/**
 * Bring a position to a page that may have it.
 * @param f (Far*)
 * @param ud (void*) Str: a GeoFix
 * @return (bool)
 */
static bool locate_one(Far* f, void* ud) {
    if (far_permission(f, PERM_LOCATION) == PERM_ALLOW || !far_up(f))
        far_post(f, (FmCall){.what = FAR_LOCATED, .text = *(const Str*)ud});
    return true;
}

/**
 * page_located of a tab that is far.
 * @param top (Page*)
 * @param fix (const GeoFix*)
 * @return (void)
 */
void far_located(Page* top, const GeoFix* fix) {
    Str bytes = str_n((const char*)fix, sizeof *fix);
    far_each(top, locate_one, &bytes);
}

/**
 * End what a page records.
 * @param f (Far*)
 * @param ud (void*) u32: bits of Permission
 * @return (bool)
 */
static bool unrecord_one(Far* f, void* ud) {
    const u32 what = *(const u32*)ud;
    far_post(f, (FmCall){.what = FAR_UNRECORD, .a = what});
    far_record_end(f, what);
    far_record_look(f);
    return true;
}

/**
 * page_stop_capture of a tab that is far.
 * @param top (Page*)
 * @param what (u32)
 * @return (void)
 */
void far_unrecord(Page* top, u32 what) { far_each(top, unrecord_one, &what); }

/**
 * Stop at a page in which the user has typed something.
 * @param f (Far*)
 * @param ud (void*)
 * @return (bool)
 */
static bool not_typed(Far* f, void* ud) {
    UNUSED(ud);
    return !f->state.typed;
}

/**
 * Tell whether the user has typed something in a tab that is far.
 * @param top (const Page*)
 * @return (bool)
 */
bool far_typed(const Page* top) { return !far_each(top, not_typed, NULL); }

/**
 * Stop at a page that would lose something, or is still coming in.
 * @param f (Far*)
 * @param ud (void*)
 * @return (bool)
 */
static bool not_at_work(Far* f, void* ud) {
    UNUSED(ud);
    return !f->busy && !f->attends;
}

/**
 * Tell whether a tab that is far would lose something by going to sleep.
 * @param top (const Page*)
 * @return (bool)
 */
bool far_attends(const Page* top) { return !far_each(top, not_at_work, NULL); }

/**
 * Take the pointer from the page that has it.
 * @param f (Far*)
 * @param ud (void*)
 * @return (bool) false: this one had it
 */
static bool unlock_one(Far* f, void* ud) {
    UNUSED(ud);
    if (!far_unlock(f, false))
        return true;
    far_post(f, (FmCall){.what = FAR_TAKE_POINTER});
    return false;
}

/**
 * page_take_pointer of a tab that is far.
 * @param top (Page*)
 * @return (bool)
 */
bool far_take_pointer(Page* top) { return !far_each(top, unlock_one, NULL); }

typedef struct Player {
    const Far* f;
    bool live;
} Player;

/**
 * Stop at the first page that plays something, or tells that it could.
 * @param f (Far*)
 * @param ud (void*) Player
 * @return (bool)
 */
static bool is_silent(Far* f, void* ud) {
    Player* p = ud;
    if (f->plays.n && (!p->f || far_media_live(f->p))) {
        p->live = far_media_live(f->p);
        p->f    = f;
    }
    return !p->live;
}

/**
 * Return the page of a tab whose player the sidebar shows: one that is heard or seen before others.
 * @param top (const Page*)
 * @return (Page*) the page of the tab when none plays
 */
Page* far_player(const Page* top) {
    Player p = {0};
    far_each(top, is_silent, &p);
    return p.f ? p.f->p : (Page*)top;
}
