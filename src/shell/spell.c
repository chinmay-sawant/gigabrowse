#include "spell.h"
#include "window_priv.h"

const SpellSource* spell_source;

static char guesses[SPELL_GUESSES][SPELL_WORD];

/**
 * PageHost.spell: pass a text on, or answer at once that nothing is wrong with it.
 * @param ud (void*) Tab
 * @param ticket (u32)
 * @param text (Str)
 * @return (void)
 */
void spell_ask(void* ud, u32 ticket, Str text) {
    const Tab* t = ud;
    if (!app.prof.set.spelling || !spell_source || !spell_source->check(ticket, text))
        page_spelled(t->page, ticket, NULL, 0);
}

/**
 * Call a function for the pages of a window until it returns true.
 * @param w (Win*)
 * @param f (bool (*)(Page*, void*))
 * @param ud (void*)
 * @return (bool) whether it did
 */
static bool pages_of(Win* w, bool (*f)(Page*, void*), void* ud) {
    if (w->peek && w->peek->page && f(w->peek->page, ud))
        return true;
    for (size_t k = 0; k < w->tabs.n; k++)
        if (w->tabs.p[k]->page && f(w->tabs.p[k]->page, ud))
            return true;
    return false;
}

/**
 * Call a function for the page of every tab, of private windows too, until it returns true.
 * @param f (bool (*)(Page*, void*))
 * @param ud (void*)
 * @return (void)
 */
static void each_page(bool (*f)(Page*, void*), void* ud) {
    KEEP_APP;
    EACH_APP(a) {
        app_enter(a);
        for (size_t i = 0; i < app.wins.n; i++)
            if (pages_of(app.wins.p[i], f, ud))
                return;
    }
}

typedef struct SpellAnswer {
    u32 ticket;
    const SpellSpan* bad;
    size_t n;
} SpellAnswer;

/**
 * Offer an answer to a page; true when it was the one that asked.
 * @param p (Page*)
 * @param ud (void*) SpellAnswer
 * @return (bool)
 */
static bool offer(Page* p, void* ud) {
    const SpellAnswer* a = ud;
    return page_spelled(p, a->ticket, a->bad, a->n);
}

/**
 * Give the answer about a text to the page that asked, if it is still there.
 * @param ticket (u32)
 * @param bad (const SpellSpan*) bytes of the text, in order
 * @param n (size_t)
 * @return (void)
 */
void spell_answer(u32 ticket, const SpellSpan* bad, size_t n) {
    each_page(offer, &(SpellAnswer){ticket, bad, n});
    plat_wake();
}

/**
 * Have a page check its text again.
 * @param p (Page*)
 * @param ud (void*)
 * @return (bool) false: go on
 */
static bool again(Page* p, void* ud) {
    page_spell_again(p);
    return false;
}

/**
 * Check spelling from now on, or stop it and take the marks away.
 * @param on (bool)
 * @return (void)
 */
void spell_switch(bool on) {
    app.prof.set.spelling = on;
    profile_save_settings(&app.prof);
    each_page(again, NULL);
    plat_wake();
}

/**
 * Make the top of the context menu of a misspelled word; return how many items it has.
 * @param word (Str)
 * @param first (int)
 * @param out (MenuItem[SPELL_ITEMS])
 * @return (int)
 */
int spell_items(Str word, int first, MenuItem out[SPELL_ITEMS]) {
    int n = spell_source ? spell_source->guess(word, guesses, SPELL_GUESSES) : 0;
    for (int i = 0; i < n; i++)
        out[i] = (MenuItem){guesses[i], first + i, false, false};
    if (!n)
        out[n++] = (MenuItem){"No Suggestions", first, true, false};
    out[n++] = (MenuItem){0};
    out[n++] = (MenuItem){"Ignore Spelling", first + SPELL_GUESSES, false, false};
    out[n++] = (MenuItem){"Learn Spelling", first + SPELL_GUESSES + 1, false, false};
    return n;
}

/**
 * Do what an item of spell_items says.
 * @param p (Page*)
 * @param word (Str)
 * @param item (int) counted from the first
 * @return (void)
 */
void spell_run(Page* p, Str word, int item) {
    if (item < SPELL_GUESSES) {
        PG(page_spell_fix(p, str_c(guesses[item])));
        return;
    }
    if (!spell_source || !word.n)
        return;
    if (item == SPELL_GUESSES)
        spell_source->ignore(word);
    else
        spell_source->learn(word);
    each_page(again, NULL);
    plat_wake();
}
