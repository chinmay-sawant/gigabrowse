#include "passkey_ask.h"
#include "window_priv.h"
#include <math.h>
#include <openssl/crypto.h>
#include <stdio.h>

#define HASTE_MS 350
#define LOOK_MS 50
#define YIELD_MS 500
#define WAIT_MS 3e5
#define WAIT_LEAST_MS 3e4
#define WAIT_MOST_MS 6e5
#define PIN_MOST 63
#define PIN_LEAST 4
#define SAY_MOST 3
#define NAME_MOST 200

bool passkey_no_haste;

/**
 * Return what the card of a window is about.
 * @param w (const Win*)
 * @return (PasskeyAsk*) or NULL
 */
PasskeyAsk* passkey_shown(const Win* w) {
    const Tab* t = win_tab((Win*)w);
    return t && t->passkey && t->passkey->step ? t->passkey : NULL;
}

/**
 * Forget the rows.
 * @param p (PasskeyAsk*)
 * @return (void)
 */
static void no_rows(PasskeyAsk* p) {
    vec_free(&p->rows);
    arena_free(&p->mem);
    p->mem = (Arena){0};
    p->at = p->first = 0;
}

/**
 * Stop asking security keys.
 * @param p (PasskeyAsk*)
 * @return (void)
 */
static void stop(PasskeyAsk* p) {
    keyrun_stop(p->run);
    p->run = NULL;
    secret_free(&p->pin);
}

/**
 * Have the card drawn and read again.
 * @param t (Tab*)
 * @return (void)
 */
static void changed(Tab* t) {
    if (!t->win || win_tab(t->win) != t)
        return;
    win_dirty(t->win, DIRTY(L_PASSKEY));
    plat_ax_changed(t->win);
}

/**
 * Go to a step.
 * @param t (Tab*)
 * @param step (PasskeyStep)
 * @return (void)
 */
static void show(Tab* t, PasskeyStep step) {
    PasskeyAsk* p = t->passkey;
    p->step       = (u8)step;
    p->since      = now_ms();
    p->kbd        = passkey_main(p);
    p->note       = NULL;
    changed(t);
    if (!step || !t->win || win_tab(t->win) != t)
        return;
    Buf b = {0};
    passkey_name(t->win, PKC_NONE, &b);
    access_say(t->win, STR_FMT, STR_ARG(buf_str(&b)));
    buf_free(&b);
}

/**
 * End the request of a tab without telling the page.
 * @param t (Tab*)
 * @return (void)
 */
static void clear(Tab* t) {
    PasskeyAsk* p = t->passkey;
    stop(p);
    no_rows(p);
    authn_ask_free(&p->ask);
    p->ask = (AuthnAsk){0};
    authn_answer_free(&p->got);
    p->got  = (AuthnAnswer){0};
    p->busy = false;
    p->due  = 0;
    if (p->step)
        show(t, PK_OFF);
}

/**
 * Forget all of a tab that goes away.
 * @param t (Tab*)
 * @return (void)
 */
void passkey_drop(Tab* t) {
    if (!t->passkey)
        return;
    clear(t);
    vec_free(&t->passkey->replaced);
    free(t->passkey);
    t->passkey = NULL;
}

/**
 * Answer the page. It may ask again at once.
 * @param t (Tab*)
 * @param r (AuthnAnswer*) is freed
 * @return (void)
 */
static void answer(Tab* t, AuthnAnswer* r) {
    const AuthnAsk* a = &t->passkey->ask;
    const u32 token   = a->token;
    authn_answer_for(a, r);
    clear(t);
    if (t->page)
        PG(page_authn_done(t->page, token, r));
    authn_answer_free(r);
}

/**
 * Refuse the request, and leave it to the page to guess why.
 * @param t (Tab*)
 * @param why (AuthnResult)
 * @return (void)
 */
static void refuse(Tab* t, AuthnResult why) { answer(t, &(AuthnAnswer){.result = why}); }

/**
 * The user does not want to. What waits in a sign-in field goes on waiting there.
 * @param t (Tab*)
 * @return (void)
 */
static void give_up(Tab* t) {
    PasskeyAsk* p = t->passkey;
    snprintf(p->no, sizeof p->no, STR_FMT, STR_ARG(p->ask.origin));
    if (!p->ask.conditional) {
        refuse(t, AUTHN_DENIED);
        return;
    }
    stop(p);
    no_rows(p);
    show(t, PK_OFF);
}

/**
 * Say something; the request is over after that.
 * @param t (Tab*)
 * @param say (const char*) static
 * @param then (AuthnResult)
 * @return (void)
 */
static void say(Tab* t, const char* say, AuthnResult then) {
    stop(t->passkey);
    t->passkey->say  = say;
    t->passkey->then = then;
    show(t, PK_SAY);
}

/**
 * PageHost.authn: a page asks. The user sees it when the tab is on show.
 * @param ud (void*)
 * @param a (AuthnAsk*) taken over
 * @return (bool)
 */
bool passkey_asked(void* ud, AuthnAsk* a) {
    Tab* t = ud;
    if (!t->win)
        return false;
    if (!t->passkey)
        t->passkey = xcalloc(1, sizeof *t->passkey);
    PasskeyAsk* p = t->passkey;
    if (a->acted)
        *p->no = p->said = 0;
    if ((!a->conditional && str_eq(str_c(p->no), a->origin)) ||
        (p->ask.token && (!p->ask.conditional || p->step)))
        return false;
    if (p->ask.token)
        vec_push(&p->replaced, p->ask.token);
    clear(t);
    p->ask            = *a;
    p->ask.user_name  = str_cut(a->user_name, NAME_MOST);
    p->ask.user_shown = str_cut(a->user_shown, NAME_MOST);
    const f64 wait    = a->timeout > 0 ? CLAMP(a->timeout, WAIT_LEAST_MS, WAIT_MOST_MS) : WAIT_MS;
    p->due            = a->conditional ? 0 : now_ms() + wait;
    plat_wake();
    return true;
}

/**
 * PageHost.authn_cancel: the page has given up, or has gone.
 * @param ud (void*)
 * @param token (u32)
 * @return (void)
 */
void passkey_called_off(void* ud, u32 token) {
    Tab* t = ud;
    if (t->passkey && token && t->passkey->ask.token == token)
        clear(t);
}

/**
 * PageHost.authn_signal.
 * @param ud (void*)
 * @param s (const AuthnSignal*)
 * @return (void)
 */
void passkey_told(void* ud, const AuthnSignal* s) { passkeys_signal(s); }

/**
 * List the passkeys of this Mac that fit.
 * @param p (PasskeyAsk*)
 * @return (bool) there are some
 */
static bool list(PasskeyAsk* p) {
    enum { MANY = 100 };

    const Passkey* k[MANY];
    const size_t n = p->ask.create ? 0 : MIN(passkeys_for(&p->ask, k, MANY), (size_t)MANY);
    no_rows(p);
    for (size_t i = 0; i < n; i++) {
        const Str name = str_c(*k[i]->name ? k[i]->name : *k[i]->shown ? k[i]->shown : "No name");
        vec_push(&p->rows, (PasskeyRow){arena_str(&p->mem, k[i]->id), arena_str(&p->mem, name)});
    }
    return n > 0;
}

/**
 * Tell whether a security key can answer a request: not when all it takes is part of a device.
 * @param a (const AuthnAsk*)
 * @return (bool)
 */
static bool key_can(const AuthnAsk* a) {
    enum { ELSEWHERE = VIA_INTERNAL | VIA_HYBRID };

    if (a->attach == ATTACH_HERE || (secrets_live() && !hid_can))
        return false;
    for (size_t i = 0; i < a->ids.n; i++)
        if (!a->ids.p[i].via || a->ids.p[i].via & ~ELSEWHERE)
            return true;
    return a->create || !a->ids.n;
}

/**
 * Ask the security keys, now or once more.
 * @param t (Tab*)
 * @return (void)
 */
static void ask_keys(Tab* t) {
    PasskeyAsk* p = t->passkey;
    stop(p);
    no_rows(p);
    p->run   = keyrun_start(&p->ask);
    p->state = RUN_WAITS;
    show(t, PK_KEY);
    plat_wake();
}

/**
 * Begin with a request whose tab is on show.
 * @param t (Tab*)
 * @return (void)
 */
static void begin(Tab* t) {
    PasskeyAsk* p     = t->passkey;
    const AuthnAsk* a = &p->ask;
    const bool key    = key_can(a);
    if (a->create && a->attach != ATTACH_KEY && passkeys_excluded(a))
        say(t, "This device already has a passkey for this account. There is no need for another.",
            AUTHN_KNOWN);
    else if (a->create && a->attach != ATTACH_KEY && passkeys_can(a) && !(a->hint_key && key))
        show(t, PK_MAKE);
    else if (list(p))
        show(t, PK_PICK);
    else if (key)
        ask_keys(t);
    else if (!a->create)
        say(t, "The passkey for this account is on another device, and not on this one.",
            AUTHN_DENIED);
    else
        say(t,
            passkeys_state() == SECRET_DENIED
                ? "The system did not let this browser use its passkeys."
            : !secret_proves() && hid_can
                ? "This browser cannot keep passkeys on this system. A security key works."
                : "This site asks for a kind of passkey that this device cannot make.",
            AUTHN_DENIED);
}

/**
 * Tell whether a request is still open, once macOS has asked for the user.
 * @param ud (const void*) the Tab
 * @return (bool)
 */
static bool still_wanted(const void* ud) {
    const Tab* t = ud;
    return t->win && t->passkey && t->passkey->busy;
}

/**
 * Ask macOS for the user, and then make a passkey or sign in with one.
 * @param t (Tab*)
 * @param id (Str) the passkey; empty: a new one
 * @return (void)
 */
static void do_here(Tab* t, Str id) {
    PasskeyAsk* p   = t->passkey;
    AuthnAsk a      = authn_ask_copy(&p->ask);
    AuthnAnswer got = {.resident = -1};
    Buf client      = {0};
    p->busy         = true;
    authn_client_data(&a, &client);
    const Str which = arena_str(&a.mem, id);
    got.result      = a.create ? passkey_make(&a, buf_str(&client), still_wanted, t, &got)
                               : passkey_sign(&a, which, buf_str(&client), &got);
    p               = t->passkey;
    if (!t->win || !p || p->ask.token != a.token)
        authn_answer_free(&got);
    else if (got.result == AUTHN_OK)
        answer(t, &got);
    else {
        authn_answer_free(&got);
        p->busy  = false;
        p->since = now_ms();
        p->note  = a.create ? "No passkey was made." : "The passkey was not used.";
        changed(t);
        if (!p->step)
            win_toast(t->win, p->note, 0);
    }
    buf_free(&client);
    authn_ask_free(&a);
}

/**
 * Take the accounts on a security key over.
 * @param p (PasskeyAsk*)
 * @param v (const RunView*)
 * @return (void)
 */
static void take_accounts(PasskeyAsk* p, const RunView* v) {
    no_rows(p);
    for (int i = 0; i < v->n; i++) {
        const AuthnAccount* w = &v->who[i];
        const Str name        = w->name.n ? w->name : w->shown.n ? w->shown : S("No name");
        vec_push(&p->rows, (PasskeyRow){{0}, arena_str(&p->mem, str_cut(name, 200))});
    }
}

/**
 * See how it stands with the security keys.
 * @param t (Tab*)
 * @return (void)
 */
static void look(Tab* t) {
    PasskeyAsk* p   = t->passkey;
    const RunView v = keyrun_look(p->run);
    if (v.state == RUN_DONE) {
        keyrun_take(p->run, &p->got);
        stop(p);
        if (p->ask.create && p->ask.attest && p->got.make.n) {
            show(t, PK_MAKER);
            return;
        }
        AuthnAnswer got = p->got;
        p->got          = (AuthnAnswer){0};
        answer(t, &got);
    } else if (v.state == RUN_FAILED && v.end == CTAP_KNOWN)
        say(t, "This security key already has a passkey for this account.", AUTHN_KNOWN);
    else if (v.state == RUN_PIN && p->state != RUN_PIN) {
        p->state = v.state;
        p->left  = v.left;
        p->wrong = v.wrong;
        show(t, PK_PIN);
    } else if (v.state == RUN_PICK && p->state != RUN_PICK) {
        p->state = v.state;
        take_accounts(p, &v);
        show(t, PK_WHO);
    } else if (v.state != p->state) {
        p->state = v.state;
        p->end   = v.end;
        show(t, PK_KEY);
    }
}

/**
 * Tell whether the card of a window is at a step that needs a security key.
 * @param w (const Win*)
 * @return (bool)
 */
static bool at_key(const Win* w) {
    const PasskeyAsk* p = passkey_shown(w);
    return p && p->step >= PK_KEY && p->step <= PK_WHO;
}

/**
 * Tell whether the security keys are to be left to another window: a key does one thing at a time,
 * and the user means the window in front.
 * @param w (const Win*)
 * @return (bool)
 */
static bool yields(const Win* w) {
    const Win* front = app_ahead()->front;
    return front && front != w && at_key(front);
}

/**
 * Look after the request of a tab.
 * @param t (Tab*)
 * @param now (f64)
 * @return (f64) in how many ms to look again
 */
static f64 watch(Tab* t, f64 now) {
    PasskeyAsk* p = t->passkey;
    if (!p)
        return INFINITY;
    while (p->replaced.n) {
        const u32 token = p->replaced.p[--p->replaced.n];
        if (t->page)
            PG(page_authn_done(t->page, token, &(AuthnAnswer){.result = AUTHN_DENIED}));
    }
    if (!p->ask.token || p->busy)
        return INFINITY;
    if (p->due && now >= p->due) {
        refuse(t, AUTHN_DENIED);
        return 0;
    }
    if (win_tab(t->win) != t || yields(t->win))
        stop(p);
    else if (!p->step && !p->ask.conditional)
        begin(t);
    else if (p->run)
        look(t);
    else if (at_key(t->win) && p->state != RUN_FAILED)
        ask_keys(t);
    const f64 left = p->due && p->ask.token ? MAX(0, p->due - now) : INFINITY;
    return p->run                                       ? LOOK_MS
           : t->win && at_key(t->win) && yields(t->win) ? MIN(left, YIELD_MS)
                                                        : left;
}

/**
 * Look after the requests of all tabs.
 * @param now (f64) now_ms
 * @return (f64) when to call again
 */
f64 passkey_pump(f64 now) {
    f64 wait = INFINITY;
    for (size_t i = 0; i < app.wins.n; i++) {
        Win* w = app.wins.p[i];
        for (size_t k = 0; k < w->tabs.n; k++)
            wait = MIN(wait, watch(w->tabs.p[k], now));
        if (w->peek)
            wait = MIN(wait, watch(w->peek, now));
    }
    return now + wait;
}

/**
 * Go on: the button at the right.
 * @param t (Tab*)
 * @return (void)
 */
static void go_on(Tab* t) {
    PasskeyAsk* p = t->passkey;
    switch ((PasskeyStep)p->step) {
    case PK_MAKE:
        do_here(t, S(""));
        break;
    case PK_PICK:
        if ((size_t)p->at < p->rows.n)
            do_here(t, p->rows.p[p->at].id);
        break;
    case PK_KEY:
        ask_keys(t);
        break;
    case PK_PIN:
        if (utf8_to_utf16_len(buf_str(&p->pin)) < PIN_LEAST || !p->run)
            break;
        p->state = RUN_WORKS;
        keyrun_pin(p->run, buf_str(&p->pin));
        secret_free(&p->pin);
        show(t, PK_KEY);
        break;
    case PK_WHO:
        p->state = RUN_WORKS;
        if (p->run)
            keyrun_pick(p->run, p->at);
        show(t, PK_KEY);
        break;
    case PK_MAKER: {
        AuthnAnswer got = p->got;
        p->got          = (AuthnAnswer){0};
        got.object      = got.make;
        answer(t, &got);
        break;
    }
    case PK_SAY:
        if (++p->said >= SAY_MOST)
            snprintf(p->no, sizeof p->no, STR_FMT, STR_ARG(p->ask.origin));
        refuse(t, p->then);
        break;
    case PK_OFF:
        break;
    }
}

/**
 * Do what a control of the card is for, unless the card came or changed just now: then that was
 * meant for the page.
 * @param w (Win*)
 * @param control (int) a PasskeyControl
 * @return (void)
 */
void passkey_press(Win* w, int control) {
    PasskeyAsk* p = passkey_shown(w);
    Tab* t        = win_tab(w);
    if (!p || p->busy || app.in_page || rect_empty(passkey_rect(w, control)) ||
        (!passkey_no_haste && !pressed_after(p->since, HASTE_MS)))
        return;
    if (w->focus == FOCUS_CHROME)
        win_focus(w, FOCUS_PAGE);
    if (control >= PKC_ROW && control < PKC_ROW + PASSKEY_ROWS) {
        p->at  = p->first + control - PKC_ROW;
        p->kbd = PKC_DO;
        go_on(t);
    } else if (control == PKC_KEY)
        ask_keys(t);
    else if (control == PKC_DO)
        go_on(t);
    else if (control == PKC_CANCEL && p->step == PK_MAKER) {
        AuthnAnswer got = p->got;
        p->got          = (AuthnAnswer){0};
        answer(t, &got);
    } else if (control == PKC_CANCEL)
        give_up(t);
}

/**
 * Tell whether the keyboard is for the card: it is as long as it would be for the page.
 * @param w (const Win*)
 * @return (PasskeyAsk*) or NULL
 */
static PasskeyAsk* has_keys(const Win* w) {
    return w->focus == FOCUS_PAGE && !app.in_page ? passkey_shown(w) : NULL;
}

/**
 * Choose another row, or go to the next button, and say what that is.
 * @param w (Win*)
 * @param p (PasskeyAsk*)
 * @param by (int) 1 or -1
 * @param rows (bool)
 * @return (void)
 */
static void step(Win* w, PasskeyAsk* p, int by, bool rows) {
    static const int order[] = {PKC_KEY, PKC_CANCEL, PKC_DO};

    const int n = (int)p->rows.n;
    int say     = PKC_NONE;
    if (rows && n) {
        p->at    = (p->at + by + n) % n;
        p->first = CLAMP(p->first, MAX(0, p->at - PASSKEY_ROWS + 1), p->at);
        p->kbd   = PKC_DO;
        say      = PKC_ROW + p->at - p->first;
    } else if (!rows) {
        int i = 0;
        while (order[i] != p->kbd)
            i++;
        do
            i = (i + by + (int)ARRAY_LEN(order)) % (int)ARRAY_LEN(order);
        while (rect_empty(p->item[order[i]]) && order[i] != p->kbd);
        say = p->kbd = order[i];
    }
    Buf b = {0};
    passkey_name(w, say, &b);
    access_say(w, STR_FMT, STR_ARG(buf_str(&b)));
    buf_free(&b);
    win_dirty(w, DIRTY(L_PASSKEY));
}

/**
 * Handle a key while the card is there: the arrows choose, Return goes on, Escape says no, and all
 * that is typed is for the PIN or for nobody.
 * @param w (Win*)
 * @param k (const KeyInfo*)
 * @param dn (bool)
 * @param done (bool*) set when it does not mean text either
 * @return (bool) true when the page is not to get it
 */
bool passkey_key(Win* w, const KeyInfo* k, bool dn, bool* done) {
    const Tab* t  = win_tab(w);
    PasskeyAsk* p = has_keys(w);
    *done         = true;
    if (!dn) {
        const bool mine = t && t->passkey && t->passkey->took;
        if (mine)
            t->passkey->took = false;
        return mine;
    }
    if (!p || k->meta)
        return false;
    p->took         = true;
    const bool down = str_eq(k->key, S("ArrowDown")), up = str_eq(k->key, S("ArrowUp"));
    if (down || up)
        step(w, p, down ? 1 : -1, true);
    else if (str_eq(k->key, S("Tab")))
        step(w, p, k->shift ? -1 : 1, false);
    else if (str_eq(k->key, S("Enter")) && !k->repeat)
        passkey_press(w, p->kbd);
    else if (str_eq(k->key, S("Escape")) && p->step == PK_SAY)
        give_up(win_tab(w));
    else if (str_eq(k->key, S("Escape")))
        passkey_press(w, PKC_CANCEL);
    else if (p->step == PK_PIN)
        *done = false;
    return true;
}

/**
 * Take typed text.
 * @param w (Win*)
 * @param s (Str)
 * @return (bool) true when the page is not to get it
 */
bool passkey_type(Win* w, Str s) {
    PasskeyAsk* p = has_keys(w);
    if (!p)
        return false;
    if (p->step == PK_PIN && p->pin.n + s.n <= PIN_MOST && !(s.n && (u8)s.p[0] < ' ')) {
        if (!p->pin.n)
            buf_reserve(&p->pin, PIN_MOST + 1);
        buf_puts(&p->pin, s);
        win_dirty(w, DIRTY(L_PASSKEY));
    }
    return true;
}

/**
 * Carry out an editing command, by its AppKit name.
 * @param w (Win*)
 * @param cmd (Str)
 * @return (bool) true when the page is not to get it
 */
bool passkey_edit(Win* w, Str cmd) {
    PasskeyAsk* p = has_keys(w);
    if (!p)
        return false;
    if (p->step == PK_PIN && str_eq(cmd, S("deleteBackward")) && p->pin.n) {
        size_t n = p->pin.n - 1;
        while (n && ((u8)p->pin.p[n] & 0xC0) == 0x80)
            n--;
        OPENSSL_cleanse(p->pin.p + n, p->pin.n - n);
        p->pin.n = n;
    } else if (p->step == PK_PIN && str_starts(cmd, S("delete")))
        secret_free(&p->pin);
    win_dirty(w, DIRTY(L_PASSKEY));
    return true;
}

/**
 * Tell whether a request waits in the sign-in fields of an origin.
 * @param t (const Tab*)
 * @param origin (Str)
 * @return (bool)
 */
bool passkey_waits(const Tab* t, Str origin) {
    const PasskeyAsk* p = t->passkey;
    return p && p->ask.token && p->ask.conditional && !p->step && !p->busy &&
           str_eq(p->ask.origin, origin);
}

/**
 * List the passkeys that it can be answered with.
 * @param t (const Tab*) see passkey_waits
 * @param out (const Passkey**)
 * @param max (size_t)
 * @return (size_t) how many there are
 */
size_t passkey_offers(const Tab* t, const Passkey** out, size_t max) {
    return passkeys_for(&t->passkey->ask, out, max);
}

/**
 * Answer the request that waits in a field.
 * @param w (Win*)
 * @param id (Str) the passkey that the user has chosen; empty: another one
 * @return (void)
 */
void passkey_use(Win* w, Str id) {
    Tab* t = win_tab(w);
    if (!t || !t->passkey || !t->passkey->ask.token)
        return;
    if (id.n)
        do_here(t, id);
    else if (passkeys_for(&t->passkey->ask, &(const Passkey*){NULL}, 1) > PASSKEY_MAX)
        begin(t);
    else
        ask_keys(t);
}
