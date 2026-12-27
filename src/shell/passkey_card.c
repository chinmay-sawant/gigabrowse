#include "passkey_ask.h"
#include "kit.h"
#include <stdio.h>

#define CARD_W 360.f
#define PAD 16.f
#define HEAD 58.f
#define ROW_H 34.f
#define LINE_H 18.f
#define FIELD_H 34.f
#define BTN_H 28.f
#define LINES 4

static const TextStyle T_PIN = {18, 600, false};

/**
 * Append what a card is about.
 * @param p (const PasskeyAsk*)
 * @param out (Buf*)
 * @return (void)
 */
void passkey_title(const PasskeyAsk* p, Buf* out) {
    static const char* const titles[] = {[PK_OFF]   = "",
                                         [PK_MAKE]  = "Create a passkey?",
                                         [PK_PICK]  = "Sign in with a passkey?",
                                         [PK_KEY]   = "Use your security key",
                                         [PK_PIN]   = "Enter the PIN of your security key",
                                         [PK_WHO]   = "Which account?",
                                         [PK_MAKER] = "Tell the site which key you have?",
                                         [PK_SAY]   = "Passkey"};
    buf_puts(out, tr_text(str_c(titles[p->step])));
}

/**
 * Return why a security key has not done what it was asked for.
 * @param end (CtapEnd)
 * @param create (bool)
 * @return (const char*)
 */
static const char* failure(CtapEnd end, bool create) {
    switch (end) {
    case CTAP_NOT_HERE:
        return "This security key has no passkey for this site.";
    case CTAP_UNFIT:
        return create ? "This security key cannot make the kind of passkey that the site wants."
                      : "This security key cannot do what the site wants.";
    case CTAP_NO_PIN:
        return "The site wants a security key with a PIN, and this one has none. Set one with the "
               "app of its maker, then try again.";
    case CTAP_PIN_PAUSED:
        return "Too many wrong PINs. Pull the security key out and plug it in again.";
    case CTAP_PIN_LOCKED:
        return "Too many wrong PINs: the security key is locked. Only a reset opens it, which "
               "deletes its passkeys.";
    case CTAP_FULL:
        return "There is no room for another passkey on this security key.";
    default:
        return "The security key did not answer as it should. Pull it out and plug it in again.";
    }
}

/**
 * Append what a card says below its title.
 * @param p (const PasskeyAsk*)
 * @param out (Buf*)
 * @return (void)
 */
void passkey_text(const PasskeyAsk* p, Buf* out) {
    if (p->note) {
        buf_puts(out, str_c(p->note));
        return;
    }
    switch ((PasskeyStep)p->step) {
    case PK_MAKE:
        buf_puts(out, tr_text(S("It takes the place of a password and stays on this device.")));
        break;
    case PK_KEY:
        if (p->state == RUN_WAITS)
            buf_puts(out, p->ask.create || p->ask.hint_key || p->ask.attach == ATTACH_KEY
                              ? tr_text(S("Plug your security key in."))
                              : tr_text(S(
                                    "This Mac has no passkey for this site. If it is on a security "
                                    "key, plug that in.")));
        else
            buf_puts(out, p->state == RUN_TOUCH ? tr_text(S("Touch your security key."))
                          : p->state == RUN_FAILED
                              ? str_c(failure(p->end, p->ask.create))
                              : tr_text(S("Reading the security key\xE2\x80\xA6")));
        break;
    case PK_PIN:
        if (p->wrong)
            buf_puts(out, tr_text(S("That PIN is wrong.")));
        if (p->left >= 0 && (p->wrong || p->left < 4))
            buf_printf(out, p->left == 1 ? tr("%s1 try is left.") : tr("%s%d tries are left."),
                       p->wrong ? " " : "", p->left);
        break;
    case PK_MAKER:
        buf_puts(out,
                 tr_text(S("The site asks for the make and model of your security key. It works "
                           "without that.")));
        break;
    case PK_SAY:
        buf_puts(out, str_c(p->say));
        break;
    default:
        break;
    }
}

/**
 * Tell whether that is something that has gone wrong.
 * @param p (const PasskeyAsk*)
 * @return (bool)
 */
bool passkey_text_bad(const PasskeyAsk* p) {
    return p->note || (p->step == PK_PIN && p->wrong) ||
           (p->step == PK_KEY && p->state == RUN_FAILED);
}

/**
 * Return the label of a button, or NULL when the card has none for it.
 * @param p (const PasskeyAsk*)
 * @param i (int) a PasskeyControl
 * @return (const char*)
 */
static const char* label(const PasskeyAsk* p, int i) {
    static const char* const go[] = {
        [PK_MAKE] = "Create", [PK_PICK] = "Sign In", [PK_PIN] = "Continue",
        [PK_WHO] = "Sign In", [PK_MAKER] = "Tell",   [PK_SAY] = "OK"};

    const bool here = p->step == PK_MAKE || p->step == PK_PICK;
    if (i == PKC_KEY)
        return here && p->ask.attach != ATTACH_HERE ? "Use Security Key" : NULL;
    if (i == PKC_CANCEL)
        return p->step == PK_MAKER ? "Don\xE2\x80\x99t Tell" : p->step == PK_SAY ? NULL : "Cancel";
    if (p->step == PK_KEY)
        return p->state == RUN_FAILED ? "Try Again" : NULL;
    return go[p->step];
}

/**
 * Return the button that stands out: what most people want, or, where the site is curious, what is
 * better for them.
 * @param p (const PasskeyAsk*)
 * @return (int) a PasskeyControl
 */
int passkey_main(const PasskeyAsk* p) { return p->step == PK_MAKER ? PKC_CANCEL : PKC_DO; }

/**
 * Break a text into lines.
 * @param s (Str)
 * @param width (f32)
 * @param out (Str*) room for LINES
 * @return (int) how many
 */
static int lines_of(Str s, f32 width, Str* out) {
    int n = 0;
    while (s.n && n < LINES) {
        size_t end = s.n;
        while (end && ui_text_w(str_sub(s, 0, end), T_TAB) > width) {
            size_t to = end - 1;
            while (to && s.p[to] != ' ')
                to--;
            if (!to)
                break;
            end = to;
        }
        out[n++] = str_sub(s, 0, end);
        s        = str_trim(str_sub(s, end, s.n));
    }
    return n;
}

/**
 * Return how many rows the card shows.
 * @param p (const PasskeyAsk*)
 * @return (int)
 */
static int rows_seen(const PasskeyAsk* p) {
    return p->step == PK_PICK || p->step == PK_WHO ? (int)MIN(p->rows.n, (size_t)PASSKEY_ROWS) : 0;
}

/**
 * Return how much the text needs.
 * @param p (const PasskeyAsk*)
 * @param width (f32)
 * @return (f32)
 */
static f32 text_height(const PasskeyAsk* p, f32 width) {
    Buf b = {0};
    Str lines[LINES];
    passkey_text(p, &b);
    const int n = b.n ? lines_of(buf_str(&b), width, lines) : 0;
    buf_free(&b);
    return n ? (f32)n * LINE_H + 10 : 0;
}

/**
 * Place the card, and all that is on it.
 * @param w (Win*)
 * @return (void)
 */
void passkey_layout(Win* w) {
    PasskeyAsk* p   = passkey_shown(w);
    const Rect page = w->g.page, find = w->g.find;
    if (!p)
        return;
    memset(p->item, 0, sizeof p->item);
    const f32 bw = MIN(CARD_W, page.w - 16), room = bw - 2 * PAD;
    const f32 top  = rect_empty(find) || find.x > page.x + (page.w + bw) / 2 + 8
                         ? page.y + 12
                         : find.y + find.h + 8;
    const f32 x    = roundf(page.x + (page.w - bw) / 2) + PAD;
    const f32 says = text_height(p, room);
    f32 y          = roundf(top) + HEAD;
    if (p->step == PK_MAKE)
        y += ROW_H + 10;
    for (int i = 0; i < rows_seen(p); i++, y += ROW_H)
        p->item[PKC_ROW + i] = (Rect){x, y, room, ROW_H - 2};
    if (rows_seen(p))
        y += 8;
    if (p->step == PK_PIN) {
        p->item[PKC_PIN] = (Rect){x, y, room, FIELD_H};
        y += FIELD_H + 10;
    }
    y += says + 4;
    const int main = passkey_main(p), order[] = {main, PKC_CANCEL + PKC_DO - main, PKC_KEY};
    f32 right = x + room;
    for (size_t k = 0; k < ARRAY_LEN(order); k++) {
        const int i   = order[k];
        const char* s = label(p, i);
        if (!s)
            continue;
        const f32 wide = roundf(ui_text_w(str_c(s), T_TAB_ON)) + 24;
        p->item[i]     = (Rect){i == PKC_KEY ? x : right - wide, y, wide, BTN_H};
        right -= wide + 8;
    }
    p->box = (Rect){x - PAD, roundf(top), bw, y + BTN_H + PAD - roundf(top)};
}

/**
 * Return the part of the window that the card draws on, its shadow included.
 * @param w (const Win*)
 * @return (Rect) empty when there is none
 */
Rect passkey_drawn(const Win* w) {
    const PasskeyAsk* p = passkey_shown(w);
    return p && !rect_empty(p->box) ? grow(p->box, 28) : (Rect){0};
}

/**
 * Return where a control of the card is.
 * @param w (const Win*)
 * @param i (int) a PasskeyControl, PKC_NONE for the card itself
 * @return (Rect) empty when it is not there
 */
Rect passkey_rect(const Win* w, int i) {
    const PasskeyAsk* p = passkey_shown(w);
    return !p || i < 0 || i >= PKC__N ? (Rect){0} : i ? p->item[i] : p->box;
}

/**
 * Return what is at a point of the card.
 * @param w (const Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId) kind H_NONE when the card is not there
 */
HitId passkey_hit(const Win* w, f32 x, f32 y) {
    if (!in(passkey_rect(w, PKC_NONE), x, y))
        return (HitId){0, 0};
    for (int i = PKC_ROW; i < PKC__N; i++)
        if (in(passkey_rect(w, i), x, y))
            return (HitId){H_PASSKEY, i};
    return (HitId){H_PASSKEY, PKC_NONE};
}

/**
 * Append the end of a name of a site, which says whose it is, as far as there is room.
 * @param s (Str)
 * @param room (f32) 0: for all
 * @param out (Buf*)
 * @return (void)
 */
static void put_end(Str s, f32 room, Buf* out) {
    const Str dots = S("\xE2\x80\xA6");
    if (room && ui_text_w(s, T_SMALL) > room) {
        const f32 rest = room - ui_text_w(dots, T_SMALL);
        while (s.n > 1 && ui_text_w(s, T_SMALL) > rest)
            s = str_sub(s, 1, s.n);
        buf_puts(out, dots);
    }
    buf_puts(out, s);
}

/**
 * Append whom a request is from: the site, and what it is shown in when that is another.
 * @param a (const AuthnAsk*)
 * @param room (f32) 0: for all
 * @param out (Buf*)
 * @return (void)
 */
static void put_site(const AuthnAsk* a, f32 room, Buf* out) {
    const Str inside = S(", inside ");
    if (!a->foreign) {
        put_end(a->rp, room, out);
        return;
    }
    Buf top = {0};
    vault_origin_shown(a->top, &top);
    if (room) {
        room -= ui_text_w(inside, T_SMALL);
        const f32 rp = ui_text_w(a->rp, T_SMALL), above = ui_text_w(buf_str(&top), T_SMALL);
        put_end(a->rp, MAX(room / 2, room - above), out);
        room = MAX(room / 2, room - rp);
    } else
        put_end(a->rp, 0, out);
    buf_puts(out, inside);
    put_end(buf_str(&top), room, out);
    buf_free(&top);
}

/**
 * Append what assistive technology calls a control of the card, or all that the card says.
 * @param w (const Win*)
 * @param i (int) a PasskeyControl
 * @param out (Buf*)
 * @return (void)
 */
void passkey_name(const Win* w, int i, Buf* out) {
    const PasskeyAsk* p = passkey_shown(w);
    if (!p)
        return;
    if (i == PKC_NONE) {
        passkey_title(p, out);
        buf_puts(out, tr_text(S(" For ")));
        put_site(&p->ask, 0, out);
        if (p->step == PK_MAKE && p->ask.user_name.n) {
            buf_puts(out, tr_text(S(", account ")));
            buf_puts(out, p->ask.user_name);
        }
        buf_puts(out, S(". "));
        passkey_text(p, out);
    } else if (i < PKC_PIN && (size_t)(p->first + i - PKC_ROW) < p->rows.n)
        buf_puts(out, p->rows.p[p->first + i - PKC_ROW].name);
    else if (i == PKC_PIN)
        buf_puts(out, tr_text(S("PIN")));
    else if (i >= PKC_KEY && label(p, i))
        buf_puts(out, str_c(label(p, i)));
}

/**
 * Draw the rows with the accounts.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param p (const PasskeyAsk*)
 * @return (void)
 */
static void paint_rows(Win* w, Canvas* c, const Theme* t, const PasskeyAsk* p) {
    for (int i = 0; i < rows_seen(p); i++) {
        const Rect r  = p->item[PKC_ROW + i];
        const int at  = p->first + i;
        const bool on = at == p->at;
        if (on)
            ui_rrect(c, r, 7, t->fill);
        else
            paint_hot(w, c, t, r, 7, H_PASSKEY, PKC_ROW + i);
        ui_icon(c, IC_PERSON, r.x + 18, r.y + r.h / 2, 16, on ? t->on_dim : t->dim);
        const bool more = i == PASSKEY_ROWS - 1 && (size_t)at + 1 < p->rows.n;
        ui_text(c, (Rect){r.x + 36, r.y, r.w - (more ? 108 : 44), r.h}, p->rows.p[at].name, T_BODY,
                on ? t->on_accent : t->text, TX_FADE);
        if (more) {
            char s[64];
            snprintf(s, sizeof s, tr("%d more"), (int)p->rows.n - at - 1);
            ui_text(c, (Rect){r.x, r.y, r.w - 10, r.h}, str_c(s), T_SMALL, on ? t->on_dim : t->dim,
                    TX_RIGHT);
        }
    }
}

/**
 * Draw the field for the PIN: a dot for each character.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param p (const PasskeyAsk*)
 * @return (void)
 */
static void paint_pin(Win* w, Canvas* c, const Theme* t, const PasskeyAsk* p) {
    const Rect r = p->item[PKC_PIN];
    const f32 px = 1 / w->dpr;
    ui_rrect(c, r, 7, t->accent);
    ui_rrect(c, grow(r, -2), 5.5f, t->card);
    ui_rrect(c, grow(r, -2), 5.5f, t->field);
    Buf dots       = {0};
    const size_t n = MIN(utf8_to_utf16_len(buf_str(&p->pin)), (size_t)30);
    for (size_t i = 0; i < n; i++)
        buf_puts(&dots, S("\xE2\x80\xA2"));
    const f32 wide = n ? ui_text_w(buf_str(&dots), T_PIN) : 0;
    if (n)
        ui_text(c, (Rect){r.x + 12, r.y, r.w - 24, r.h}, buf_str(&dots), T_PIN, t->text, TX_CLIP);
    const Paint ink = paint_color(t->text);
    if (w->key && w->focus == FOCUS_PAGE)
        canvas_fill_rect(
            c, (Rect){snap(r.x + 12 + wide + (n ? 1 : 0), w->dpr), r.y + 9, MAX(1.f, px), r.h - 18},
            &ink);
    buf_free(&dots);
}

/**
 * Draw the buttons.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param p (const PasskeyAsk*)
 * @return (void)
 */
static void paint_buttons(Win* w, Canvas* c, const Theme* t, const PasskeyAsk* p) {
    for (int i = PKC_KEY; i <= PKC_DO; i++) {
        const Rect r = p->item[i];
        if (rect_empty(r))
            continue;
        const bool main = i == passkey_main(p);
        if (p->kbd == i && !main) {
            ui_rrect(c, grow(r, 3), 10, t->accent);
            ui_rrect(c, grow(r, 1), 8, t->card);
        }
        if (main)
            ui_rrect(c, r, 7, t->fill);
        else
            paint_quiet(c, t, r, 1 / w->dpr);
        paint_hot(w, c, t, r, 7, H_PASSKEY, i);
        ui_text(c, r, str_c(label(p, i)), T_TAB_ON, main ? t->on_accent : t->text, TX_CENTER);
    }
}

/**
 * Draw the card.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void passkey_paint(Win* w, Canvas* c, const Theme* t) {
    const PasskeyAsk* p = passkey_shown(w);
    if (!p || rect_empty(p->box))
        return;
    const Rect box = p->box;
    const f32 x = box.x + PAD, room = box.w - 2 * PAD;
    Buf b = {0};
    Str lines[LINES];
    paint_card(c, t, box, 12, 1 / w->dpr);
    ui_icon(c, IC_KEY, x + 10, box.y + 30, 20, t->link);
    passkey_title(p, &b);
    ui_text(c, (Rect){x + 32, box.y + 12, room - 32, 18}, buf_str(&b), T_BOLD, t->text, TX_FADE);
    b.n = 0;
    put_site(&p->ask, room - 32, &b);
    ui_text(c, (Rect){x + 32, box.y + 31, room - 32, 16}, buf_str(&b), T_SMALL, t->dim, TX_FADE);
    b.n   = 0;
    f32 y = box.y + HEAD;
    if (p->step == PK_MAKE) {
        const Rect r = {x, y, room, ROW_H};
        paint_quiet(c, t, r, 1 / w->dpr);
        ui_icon(c, IC_PERSON, r.x + 18, r.y + r.h / 2, 16, t->dim);
        ui_text(c, (Rect){r.x + 36, r.y, r.w - 46, r.h},
                p->ask.user_name.n ? p->ask.user_name : S("No name"), T_BODY, t->text, TX_FADE);
        y += ROW_H + 10;
    }
    paint_rows(w, c, t, p);
    y += rows_seen(p) ? (f32)rows_seen(p) * ROW_H + 8 : 0;
    if (p->step == PK_PIN) {
        paint_pin(w, c, t, p);
        y += FIELD_H + 10;
    }
    passkey_text(p, &b);
    const int n = b.n ? lines_of(buf_str(&b), room, lines) : 0;
    for (int i = 0; i < n; i++, y += LINE_H)
        ui_text(c, (Rect){x, y, room, LINE_H}, lines[i], T_TAB,
                passkey_text_bad(p) ? t->bad : t->text, TX_FADE);
    paint_buttons(w, c, t, p);
    buf_free(&b);
}
