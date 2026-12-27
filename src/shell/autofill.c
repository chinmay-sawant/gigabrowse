#include "autofill.h"
#include "window_priv.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>

#define SETS_MAX 200
#define PART_MAX 400
#define FIELDS_MAX 40
#define CARD_ID (1 << 30)

static const char* const keys[SET__N] = {
    [SET_GIVEN] = "given",   [SET_FAMILY] = "family", [SET_COMPANY] = "company",
    [SET_LINE1] = "line1",   [SET_LINE2] = "line2",   [SET_ZIP] = "zip",
    [SET_CITY] = "city",     [SET_REGION] = "region", [SET_COUNTRY] = "country",
    [SET_TEL] = "tel",       [SET_EMAIL] = "email",   [SET_NUMBER] = "number",
    [SET_HOLDER] = "holder", [SET_MONTH] = "month",   [SET_YEAR] = "year"};

typedef VEC(FillSet) Sets;
static Sets sets[2];
static const Profile* owner;
static bool read_cards;
static SecretState state;
static u32 gen = 1, last_id;

static struct {
    FillSet s;
    size_t at;
} removed;

/**
 * Free the texts of a set, overwritten.
 * @param s (FillSet*)
 * @return (void)
 */
static void set_free(FillSet* s) {
    for (int i = 0; i < SET__N; i++)
        if (s->f[i]) {
            OPENSSL_cleanse(s->f[i], strlen(s->f[i]));
            free(s->f[i]);
        }
    *s = (FillSet){0};
}

/**
 * Free a list of sets.
 * @param l (Sets*)
 * @return (void)
 */
static void sets_free(Sets* l) {
    for (size_t i = 0; i < l->n; i++)
        set_free(&l->p[i]);
    vec_free(l);
}

/**
 * Return the name under which the cards of the profile are kept, as printf writes it.
 * @param out (char*)
 * @param cap (size_t)
 * @return (const char*)
 */
static const char* store_name(char* out, size_t cap) {
    snprintf(out, cap, "cards %s", owner && owner->dir ? owner->dir : "in memory");
    return out;
}

/**
 * Take the lines of a kind out of a text.
 * @param text (Buf*) taken apart in place
 * @param card (bool)
 * @param out (Sets*)
 * @param rest (Buf*) gets the lines that are none, or NULL
 * @return (void)
 */
static void parse(Buf* text, bool card, Sets* out, Buf* rest) {
    Str f[FIELDS_MAX];
    size_t pos = 0;
    int n;
    while ((n = next_rec(text, &pos, f, FIELDS_MAX)) > 0) {
        if (n < 2 || !str_eq(f[0], card ? S("card") : S("address"))) {
            if (rest && n && f[0].n)
                put_rec(rest, n, f);
            continue;
        }
        const u32 id = (u32)CLAMP(atoi(f[1].p), 0, CARD_ID - 1);
        FillSet s    = {.id = id && card ? id | CARD_ID : id, .card = card};
        for (int i = 2; i + 1 < n; i += 2)
            for (int k = card ? SET_CARD : 0; k < (card ? SET__N : SET_CARD); k++)
                if (!s.f[k] && str_eq(f[i], str_c(keys[k])))
                    s.f[k] = str_dupz(str_sub(f[i + 1], 0, PART_MAX));
        for (int k = 0; k < SET__N; k++)
            s.f[k] = s.f[k] ? s.f[k] : str_dupz(S(""));
        if (!s.id || out->n >= SETS_MAX || (card && !card_valid(str_c(s.f[SET_NUMBER])))) {
            set_free(&s);
            continue;
        }
        last_id = MAX(last_id, id);
        vec_push(out, s);
    }
}

/**
 * Write a list of sets as text.
 * @param l (const Sets*)
 * @param out (Buf*)
 * @return (void)
 */
static void compose(const Sets* l, Buf* out) {
    for (size_t i = 0; i < l->n; i++) {
        const FillSet* s = &l->p[i];
        Str f[2 + 2 * SET__N];
        char id[16];
        int n = 0;
        snprintf(id, sizeof id, "%u", s->id & ~(u32)CARD_ID);
        f[n++] = s->card ? S("card") : S("address");
        f[n++] = str_c(id);
        for (int k = 0; k < SET__N; k++)
            if (*s->f[k]) {
                f[n++] = str_c(keys[k]);
                f[n++] = str_c(s->f[k]);
            }
        put_rec(out, n, f);
    }
}

/**
 * Read the addresses or the cards, those with their numbers.
 * @param card (bool)
 * @param out (Sets*) a list of its own; free it with sets_free
 * @param rest (Buf*) lines of a newer version, which stay when it is written; or NULL
 * @return (SecretState) SECRET_OK also when there are none yet
 */
static SecretState fetch(bool card, Sets* out, Buf* rest) {
    char name[1200];
    Buf t         = {0};
    SecretState s = SECRET_OK;
    if (card) {
        s = secret_read(store_name(name, sizeof name), &t);
        if (s == SECRET_OK)
            parse(&t, true, out, rest);
    } else {
        Sets none = {0};
        if (rest && profile_file_read(owner, "addresses", &t))
            parse(&t, false, &none, rest);
        sets_free(&none);
        t.n = 0;
        compose(&sets[0], &t);
        parse(&t, false, out, NULL);
    }
    secret_free(&t);
    return s == SECRET_NONE ? SECRET_OK : s;
}

/**
 * Make the list of cards that stays in memory: without their numbers.
 * @param l (const Sets*)
 * @return (void)
 */
static void index_cards(const Sets* l) {
    sets_free(&sets[1]);
    for (size_t i = 0; i < l->n; i++) {
        FillSet s = {
            .id = l->p[i].id, .card = true, .brand = card_brand(str_c(l->p[i].f[SET_NUMBER])).p};
        for (int k = 0; k < SET__N; k++) {
            const Str v = str_c(l->p[i].f[k]);
            s.f[k]      = str_dupz(k == SET_NUMBER ? str_sub(v, v.n - MIN(v.n, 4), v.n) : v);
        }
        vec_push(&sets[1], s);
    }
    gen++;
}

/**
 * Return whether the cards could be read. It is tried once.
 * @return (SecretState)
 */
SecretState fills_state(void) {
    if (read_cards)
        return state;
    Sets l     = {0};
    read_cards = true;
    state      = fetch(true, &l, NULL);
    index_cards(&l);
    sets_free(&l);
    return state;
}

/**
 * Have the cards read once more when that has failed: the user may say yes this time.
 * @return (void)
 */
void fills_retry(void) { read_cards &= state == SECRET_OK; }

/**
 * Write the addresses or the cards. When that fails, all is as it was before.
 * @param card (bool)
 * @param l (Sets*) taken over and emptied
 * @param rest (Buf*) freed
 * @return (bool)
 */
static bool store(bool card, Sets* l, Buf* rest) {
    char name[1200];
    Buf t = {0};
    buf_puts(&t, buf_str(rest));
    compose(l, &t);
    const bool ok = card ? secret_write(store_name(name, sizeof name), buf_str(&t)) == SECRET_OK
                         : profile_file_write(owner, "addresses", buf_str(&t));
    secret_free(&t);
    secret_free(rest);
    if (ok && card) {
        index_cards(l);
        read_cards = true;
        state      = SECRET_OK;
    } else if (ok) {
        const Sets was = sets[0];
        sets[0]        = *l;
        *l             = was;
        gen++;
    }
    sets_free(l);
    return ok;
}

/**
 * Free all sets in memory.
 * @return (void)
 */
void fills_close(void) {
    set_free(&removed.s);
    sets_free(&sets[0]);
    sets_free(&sets[1]);
    owner      = NULL;
    read_cards = false;
    gen++;
}

/**
 * Begin with the sets of a profile. Its cards are read when they are needed.
 * @param p (const Profile*)
 * @return (void)
 */
void fills_open(const Profile* p) {
    Buf t = {0};
    fills_close();
    owner = p;
    if (profile_file_read(p, "addresses", &t))
        parse(&t, false, &sets[0], NULL);
    buf_free(&t);
}

/**
 * Return the number of addresses or of cards.
 * @param card (bool)
 * @return (size_t)
 */
size_t fills_count(bool card) {
    if (card)
        fills_state();
    return sets[card].n;
}

/**
 * Return an address or a card by its place.
 * @param card (bool)
 * @param i (size_t)
 * @return (const FillSet*)
 */
const FillSet* fills_at(bool card, size_t i) { return &sets[card].p[i]; }

/**
 * Return a set by its number, or NULL.
 * @param id (u32)
 * @return (const FillSet*)
 */
const FillSet* fills_find(u32 id) {
    for (int card = 0; card <= 1; card++)
        for (size_t i = 0; i < fills_count(card); i++)
            if (sets[card].p[i].id == id)
                return &sets[card].p[i];
    return NULL;
}

/**
 * Return a number that every change of the sets makes larger.
 * @return (u32)
 */
u32 fills_gen(void) { return gen; }

/**
 * Return the set with a number in a list, or NULL.
 * @param l (const Sets*)
 * @param id (u32)
 * @return (FillSet*)
 */
static FillSet* in_list(const Sets* l, u32 id) {
    for (size_t i = 0; i < l->n; i++)
        if (l->p[i].id == id)
            return &l->p[i];
    return NULL;
}

/**
 * Return a number that no set of a list has.
 * @param l (const Sets*)
 * @param card (bool)
 * @return (u32)
 */
static u32 new_id(const Sets* l, bool card) {
    u32 id;
    do {
        last_id = last_id % (CARD_ID - 1) + 1;
        id      = last_id | (card ? CARD_ID : 0);
    } while (in_list(l, id));
    return id;
}

/**
 * Put a set into a list, as the first when it is new.
 * @param l (Sets*)
 * @param id (u32) 0: a new one
 * @param card (bool)
 * @param f (const Str*) SET__N of them
 * @return (u32) its number; 0 when there is none with that number, or too many
 */
static u32 put(Sets* l, u32 id, bool card, const Str* f) {
    FillSet* s = id ? in_list(l, id) : NULL;
    if ((id && !s) || (!id && l->n >= SETS_MAX))
        return 0;
    if (!s) {
        FillSet none = {.id = new_id(l, card), .card = card};
        for (int k = 0; k < SET__N; k++)
            none.f[k] = str_dupz(S(""));
        vec_insert(l, 0, none);
        s = &l->p[0];
    }
    for (int k = card ? SET_CARD : 0; k < (card ? SET__N : SET_CARD); k++) {
        if (k == SET_NUMBER && !f[k].n)
            continue;
        OPENSSL_cleanse(s->f[k], strlen(s->f[k]));
        free(s->f[k]);
        s->f[k] = str_dupz(str_sub(f[k], 0, PART_MAX));
    }
    return s->id;
}

/**
 * Add a set or change one.
 * @param id (u32) 0: a new one
 * @param card (bool)
 * @param f (const Str[SET__N])
 * @return (u32) its number, or 0 when it could not be saved
 */
u32 fills_put(u32 id, bool card, const Str f[SET__N]) {
    Sets l   = {0};
    Buf rest = {0};
    if (fetch(card, &l, &rest) == SECRET_OK && (id = put(&l, id, card, f)))
        return store(card, &l, &rest) ? id : 0;
    sets_free(&l);
    secret_free(&rest);
    return 0;
}

/**
 * Move a set to the front of its list, or take it out into `removed`.
 * @param id (u32)
 * @param out (bool)
 * @return (bool)
 */
static bool move(u32 id, bool out) {
    const FillSet* s = fills_find(id);
    if (!s)
        return false;
    const bool card = s->card;
    Sets l          = {0};
    Buf rest        = {0};
    FillSet x       = {0};
    size_t at       = 0;
    if (fetch(card, &l, &rest) == SECRET_OK)
        while (at < l.n && l.p[at].id != id)
            at++;
    if (at >= l.n) {
        sets_free(&l);
        secret_free(&rest);
        return false;
    }
    x = l.p[at];
    vec_remove(&l, at);
    if (!out) {
        vec_insert(&l, 0, x);
        return store(card, &l, &rest);
    }
    if (!store(card, &l, &rest)) {
        set_free(&x);
        return false;
    }
    set_free(&removed.s);
    removed.s  = x;
    removed.at = at;
    return true;
}

/**
 * Remove a set; fills_undo brings it back.
 * @param id (u32)
 * @return (bool)
 */
bool fills_remove(u32 id) { return move(id, true); }

/**
 * Note that a set was used: it is the first from now on.
 * @param id (u32)
 * @return (void)
 */
void fills_used(u32 id) {
    const FillSet* s = fills_find(id);
    if (s && sets[s->card].p[0].id != id)
        move(id, false);
}

/**
 * Bring back the set that was removed last. When that fails, it can be tried again.
 * @return (bool)
 */
bool fills_undo(void) {
    const bool card = removed.s.card;
    Sets l          = {0};
    Buf rest        = {0};
    if (!removed.s.id || fetch(card, &l, &rest) != SECRET_OK) {
        sets_free(&l);
        secret_free(&rest);
        return false;
    }
    FillSet again = {.id = removed.s.id, .card = card};
    if (in_list(&l, again.id))
        again.id = new_id(&l, card);
    for (int k = 0; k < SET__N; k++)
        again.f[k] = str_dupz(str_c(removed.s.f[k]));
    vec_insert(&l, MIN(removed.at, l.n), again);
    const bool ok = store(card, &l, &rest);
    if (ok)
        set_free(&removed.s);
    return ok;
}

/**
 * Read the whole number of a card. The caller has asked the owner of the computer.
 * @param id (u32)
 * @param out (Buf*) free it with secret_free
 * @return (bool)
 */
bool fills_number(u32 id, Buf* out) {
    Sets l = {0};
    if (fetch(true, &l, NULL) == SECRET_OK)
        for (size_t i = 0; i < l.n; i++)
            if (l.p[i].id == id)
                buf_puts(out, str_c(l.p[i].f[SET_NUMBER]));
    sets_free(&l);
    return out->n > 0;
}
