#include "../../src/shell/danger.h"
#include "../../src/shell/vault.h"
#include "../../src/shell/window_priv.h"
#include "../scratch.h"
#include "../test.h"
#include <stdio.h>
#include <string.h>

#define SITE "https://example.com"
#define FIELDS "<input id=u autocomplete=username><input id=p type=password>"
#define GOES                                                                                       \
    "onsubmit=\"event.preventDefault();fetch('data:,');document.body.innerHTML='You are in'\""
#define SHUTS "onsubmit=\"event.preventDefault();document.body.innerHTML='Never mind'\""
#define STAYS "onsubmit=\"event.preventDefault()\""
#define FORM(does, fields)                                                                         \
    "<!doctype html><style>body{margin:40px}input,button{display:block;width:260px;height:30px;"   \
    "margin:20px 0}</style><form id=f " does ">" fields "<button id=go>Go</button></form>"

static Win* w;

/**
 * Bring the window up to date.
 * @return (void)
 */
static void settle(void) {
    app_pump(now_ms());
    win_frame(w, now_ms());
    chrome_layout(w);
}

/**
 * Check the result of a script in the page as text.
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(const char* js, const char* want) {
    Buf b = {0};
    page_eval(win_tab(w)->page, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Load markup as a page of the web into the tab.
 * @param html (const char*)
 * @param url (const char*)
 * @return (void)
 */
static void load(const char* html, const char* url) {
    Page* p = win_tab(w)->page;
    page_load_html(p, str_c(html), str_c(url));
    page_run(p, 2000);
    win_focus(w, FOCUS_PAGE);
    settle();
}

/**
 * Click a window point.
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void press(f32 x, f32 y) {
    win_mouse_move(w, x, y, (Mods){0}, x, y);
    win_frame(w, now_ms());
    win_mouse_down(w, x, y, 0, 1, (Mods){0}, x, y);
    win_mouse_up(w, x, y, 0, 1, (Mods){0}, x, y);
    settle();
}

/**
 * Click the element of the page with an id.
 * @param id (const char*)
 * @return (void)
 */
static void click(const char* id) {
    Element* e = doc_by_id(page_document(win_tab(w)->page), atom(str_c(id)));
    Box* b     = e ? box_of(&e->n) : NULL;
    CHECK(b != NULL);
    if (!b)
        return;
    const Rect r = box_page_rect(b, false);
    press(w->g.page.x + r.x + r.w / 2, w->g.page.y + r.y + r.h / 2);
    page_run(win_tab(w)->page, 500);
    settle();
}

/**
 * Press and release a key.
 * @param name (const char*)
 * @return (void)
 */
static void key(const char* name) {
    KeyInfo k = {.key = str_c(name), .code = str_c(name)};
    win_key(w, &k, true);
    win_key(w, &k, false);
    settle();
}

/**
 * Press Return in a field, as the system reports it: the key, and then what it means.
 * @return (void)
 */
static void enter(void) {
    KeyInfo k = {.key = S("Enter"), .code = S("Enter")};
    win_key(w, &k, true);
    win_edit(w, "insertNewline");
    win_key(w, &k, false);
    page_run(win_tab(w)->page, 200);
    settle();
    settle();
}

/**
 * Press a control of the card, long enough after it came.
 * @param c (int) a LoginControl
 * @return (void)
 */
static void control(int c) {
    if (w->login)
        w->login->since -= 1000;
    const Rect r = login_rect(w, c);
    CHECK(!rect_empty(r));
    if (!rect_empty(r))
        press(r.x + r.w / 2, r.y + r.h / 2);
}

/**
 * Sign in as the user does, with a page that has the two fields.
 * @param html (const char*)
 * @param url (const char*)
 * @param user (const char*) NULL: leave the field alone
 * @param pass (const char*) NULL: likewise
 * @return (void)
 */
static void sign_in(const char* html, const char* url, const char* user, const char* pass) {
    load(html, url);
    if (user) {
        click("u");
        win_insert_text(w, str_c(user));
        settle();
        if (login_mode(w) == LOGIN_PICK)
            key("Escape");
    }
    if (pass) {
        click("p");
        win_insert_text(w, str_c(pass));
        settle();
    }
    click("go");
    settle();
    settle();
    for (int i = 0; i < 20 && win_tab(w)->offer && !win_tab(w)->offer->ready; i++) {
        os_sleep(5);
        settle();
    }
}

/**
 * Start again with an empty vault that opens when it is asked for.
 * @return (void)
 */
static void fresh(void) {
    vault_open(app.prof.dir);
    secret_free(&secret_stand_in.data);
    secret_stand_in          = (SecretStandIn){.owner = true};
    app.prof.set.vault_offer = true;
    app.prof.incognito       = false;
    login_drop(win_tab(w));
    load("nothing", "https://nothing.example/");
}

/**
 * Check the password of an account.
 * @param origin (const char*)
 * @param user (const char*)
 * @param pass (const char*) NULL: there is no such account
 * @return (void)
 */
static void has(const char* origin, const char* user, const char* pass) {
    const Login *l[9], *found = NULL;
    const size_t n = vault_for(str_c(origin), l, 9);
    for (size_t i = 0; i < MIN(n, (size_t)9); i++)
        found = strcmp(l[i]->user, user) ? found : l[i];
    CHECK((found != NULL) == (pass != NULL));
    LoginSecret s;
    if (!found || !pass || !vault_unlock("test") || !vault_secret(found->id, &s))
        return;
    CHECK_STR(s.pass, str_c(pass));
    login_secret_free(&s);
}

/**
 * Sign-ins that work are offered to be kept, known ones are not, and others to be updated.
 * @return (void)
 */
static void offers(void) {
    fresh();
    sign_in(FORM(GOES, FIELDS), SITE "/login", "ann", "first");
    CHECK(login_mode(w) == LOGIN_SAVE && !vault_count());
    CHECK(!login_offer(w)->known);
    w->login->since = now_ms();
    login_press(w, LC_SAVE);
    CHECK(login_mode(w) == LOGIN_SAVE && !vault_count());
    control(LC_SAVE);
    CHECK(login_mode(w) == LOGIN_OFF && !win_tab(w)->offer);
    has(SITE, "ann", "first");
    sign_in(FORM(GOES, FIELDS), SITE "/login", "ann", "first");
    CHECK(login_mode(w) == LOGIN_OFF && !win_tab(w)->offer);
    sign_in(FORM(GOES, FIELDS), SITE "/other", "ann", "second");
    CHECK(login_mode(w) == LOGIN_SAVE && login_offer(w)->known);
    CHECK(rect_empty(login_rect(w, LC_NEVER)) && rect_empty(login_rect(w, LC_WHO)));
    control(LC_LATER);
    has(SITE, "ann", "first");
    sign_in(FORM(GOES, FIELDS), SITE "/other", "ann", "second");
    control(LC_SAVE);
    has(SITE, "ann", "second");
    sign_in(FORM(GOES, FIELDS), SITE "/", "bob", "third");
    CHECK(login_mode(w) == LOGIN_SAVE && !login_offer(w)->known);
    control(LC_SAVE);
    CHECK(vault_count() == 2);
    sign_in(FORM(STAYS, FIELDS), SITE "/", "cid", "wrong");
    CHECK(login_mode(w) == LOGIN_OFF);
    CHECK(secret_stand_in.asked == 1);
}

/**
 * A page that asks for the password only is about the account that the user says.
 * @return (void)
 */
static void nameless(void) {
    fresh();
    vault_put(S(SITE), S("ann"), S("a1"));
    os_sleep(2);
    vault_put(S(SITE), S("bob"), S("b1"));
    sign_in(FORM(GOES, "<input id=p type=password>"), SITE "/", NULL, "b1");
    CHECK(login_mode(w) == LOGIN_OFF);
    sign_in(FORM(GOES, "<input id=p type=password>"), SITE "/", NULL, "b2");
    CHECK(login_mode(w) == LOGIN_SAVE && !rect_empty(login_rect(w, LC_WHO)));
    Buf b = {0};
    login_name(w, LC_WHO, &b);
    CHECK_STR(buf_str(&b), S("Account: bob"));
    buf_free(&b);
    control(LC_SAVE);
    has(SITE, "ann", "a1");
    has(SITE, "bob", "b2");
    CHECK(vault_count() == 2);
}

/**
 * The name on one page and the password on the next, as many sites have it.
 * @return (void)
 */
static void two_steps(void) {
    fresh();
    sign_in(FORM(GOES, "<input id=u autocomplete=username>"), SITE "/", "ann", NULL);
    CHECK(login_mode(w) == LOGIN_OFF && win_tab(w)->offer);
    sign_in(FORM(GOES, "<input id=p type=password>"), SITE "/two", NULL, "pw");
    CHECK(login_mode(w) == LOGIN_SAVE);
    control(LC_SAVE);
    has(SITE, "ann", "pw");
    sign_in(FORM(GOES, "<input id=u autocomplete=username>"), SITE "/", "eve", NULL);
    sign_in(FORM(GOES, "<input id=p type=password>"), "https://other.example/", NULL, "pw");
    CHECK(login_offer(w) && !login_offer(w)->sent.user.n);
    login_drop(win_tab(w));
}

/**
 * What only looks like a sign-in that worked: a dialog that is closed, and a form that is away for
 * a moment. And a name typed after a sign-in takes the question about it not away.
 * @return (void)
 */
static void not_yet(void) {
    fresh();
    sign_in(FORM(SHUTS, FIELDS), SITE "/", "ann", "pw");
    CHECK(login_mode(w) == LOGIN_OFF && win_tab(w)->offer && !win_tab(w)->offer->ready);
    login_sure_ms = 6e4;
    sign_in(
        FORM("onsubmit=\"event.preventDefault();fetch('data:,');p.style.display='none'\"", FIELDS),
        SITE "/", "ann", "pw");
    CHECK(login_mode(w) == LOGIN_OFF && win_tab(w)->offer->passed > 0);
    eval("p.style.display=''", "");
    page_run(win_tab(w)->page, 100);
    settle();
    CHECK(win_tab(w)->offer && !win_tab(w)->offer->passed);
    login_sure_ms = 0;
    settle();
    CHECK(login_mode(w) == LOGIN_OFF);
    sign_in(FORM("onsubmit=\"event.preventDefault();fetch('data:,');p.remove()\"", FIELDS),
            SITE "/", "ann", "pw");
    CHECK(login_mode(w) == LOGIN_SAVE);
    click("u");
    click("go");
    CHECK(login_mode(w) == LOGIN_SAVE && login_offer(w)->sent.pass.n);
    login_drop(win_tab(w));
}

/**
 * A page that looks at the password by itself, without a request: it counts when it was entered
 * with Return and the page lets the user in at once, not when the form was closed.
 * @return (void)
 */
static void alone(void) {
    fresh();
    load(FORM(SHUTS, FIELDS), SITE "/");
    click("u");
    win_insert_text(w, S("ann"));
    click("p");
    win_insert_text(w, S("pw"));
    enter();
    CHECK(login_mode(w) == LOGIN_SAVE);
    control(LC_SAVE);
    has(SITE, "ann", "pw");
    load(FORM(STAYS, FIELDS), SITE "/");
    click("p");
    win_insert_text(w, S("wrong"));
    enter();
    CHECK(win_tab(w)->offer && !win_tab(w)->offer->gone);
    win_tab(w)->offer->at -= 5000;
    eval("void f.remove()", "undefined");
    settle();
    CHECK(login_mode(w) == LOGIN_OFF && win_tab(w)->offer->gone > 0);
    win_tab(w)->offer->at -= 2e4;
    win_tab(w)->offer->gone -= 2e4;
    settle();
    CHECK(!win_tab(w)->offer->sent.pass.n);
    login_drop(win_tab(w));
}

/**
 * A form that leads to a dangerous site ends at the warning: that is no sign-in that worked.
 * @return (void)
 */
static void warned(void) {
    size_t bad;
    fresh();
    danger_use(0, danger_compile(S("evil.example\n"), DANGER_PHISHING, 1, &bad, NULL));
    sign_in(FORM("action='https://evil.example/in' method=post", FIELDS), SITE "/", "ann", "pw");
    Tab* t = win_tab(w);
    for (int i = 0; i < 100 && !t->danger; i++) {
        page_run(t->page, 100);
        settle();
    }
    settle();
    CHECK(t->danger && *t->danger);
    CHECK(login_mode(w) == LOGIN_OFF && !vault_count());
    CHECK(!t->offer || (!t->offer->ready && !t->offer->sent.pass.n));
    danger_use(0, NULL);
}

/**
 * A page that changes a password without naming the account: a strong one is kept at once, and
 * becomes that of the account when the user says so.
 * @return (void)
 */
static void changed(void) {
    fresh();
    vault_put(S(SITE), S("ann"), S("a1"));
    os_sleep(2);
    vault_put(S(SITE), S("bob"), S("b1"));
    load(FORM(GOES, "<input id=o type=password autocomplete=current-password><input id=p "
                    "type=password autocomplete=new-password>"),
         SITE "/");
    click("p");
    control(LC_MADE);
    CHECK(vault_count() == 3);
    click("go");
    settle();
    settle();
    CHECK(login_mode(w) == LOGIN_SAVE && login_offer(w)->known);
    Buf b = {0};
    login_name(w, LC_WHO, &b);
    CHECK_STR(buf_str(&b), S("Account: bob"));
    buf_free(&b);
    control(LC_SAVE);
    CHECK(vault_count() == 2);
    has(SITE, "ann", "a1");
    const Login* l;
    LoginSecret s;
    CHECK(vault_for(S(SITE), &l, 1) == 2 && !strcmp(l->user, "bob"));
    CHECK(vault_unlock("test") && vault_secret(l->id, &s) && s.pass.n == 20);
    CHECK_STR(s.old, S("b1"));
    login_secret_free(&s);
}

/**
 * Nothing is kept where the user does not want it, nor from private windows.
 * @return (void)
 */
static void refrains(void) {
    fresh();
    sign_in(FORM(GOES, FIELDS), SITE "/", "ann", "pw");
    control(LC_NEVER);
    sign_in(FORM(GOES, FIELDS), SITE "/", "ann", "pw");
    CHECK(login_mode(w) == LOGIN_OFF && !vault_count());
    sign_in(FORM(GOES, FIELDS), "https://www.example.com/", "ann", "pw");
    CHECK(login_mode(w) == LOGIN_SAVE);
    control(LC_LATER);
    app.prof.set.vault_offer = false;
    sign_in(FORM(GOES, FIELDS), "https://b.example/", "ann", "pw");
    CHECK(login_mode(w) == LOGIN_OFF);
    fresh();
    vault_put(S(SITE), S("ann"), S("pw"));
    app.prof.incognito = true;
    Buf before         = {0};
    buf_puts(&before, buf_str(&secret_stand_in.data));
    sign_in(FORM(GOES, FIELDS), SITE "/", "ann", "other");
    CHECK(login_mode(w) == LOGIN_OFF && !win_tab(w)->offer);
    load(FORM(GOES, "<input id=u><input id=p type=password autocomplete=new-password>"), SITE "/");
    click("p");
    CHECK(login_mode(w) == LOGIN_PICK);
    control(LC_MADE);
    eval("p.value.length > 11", "true");
    ((Login*)vault_at(0))->used = 1;
    click("p");
    control(LC_ROW);
    eval("p.value", "pw");
    CHECK_STR(buf_str(&secret_stand_in.data), buf_str(&before));
    buf_free(&before);
    app.prof.incognito = false;
}

/**
 * A keychain that refuses says so and loses nothing of what the user may try again.
 * @return (void)
 */
static void refused(void) {
    fresh();
    sign_in(FORM(GOES, FIELDS), SITE "/", "ann", "pw");
    secret_stand_in.state = SECRET_DENIED;
    control(LC_SAVE);
    CHECK(login_mode(w) == LOGIN_SAVE && strstr(w->toast.text, "refused"));
    control(LC_NEVER);
    CHECK(strstr(w->toast.text, "did not take this down"));
    secret_stand_in.state = SECRET_OK;
    sign_in(FORM(GOES, FIELDS), SITE "/", "ann", "pw");
    CHECK(login_mode(w) == LOGIN_SAVE);
    secret_stand_in.state = SECRET_OK;
    control(LC_SAVE);
    CHECK(login_mode(w) == LOGIN_OFF);
    has(SITE, "ann", "pw");
}

/**
 * The user picks an account with the mouse or the keys, and only then the page gets anything.
 * @return (void)
 */
static void fills(void) {
    fresh();
    vault_put(S(SITE), S("ann"), S("a1"));
    os_sleep(2);
    vault_put(S(SITE), S("bob"), S("b1"));
    load(FORM(STAYS, FIELDS), SITE "/");
    eval("var log=[];for(const t of ['input','change','keydown','keyup'])addEventListener(t,"
         "e=>log.push(t+(e.key||'')),true);void u.focus()",
         "undefined");
    settle();
    CHECK(login_mode(w) == LOGIN_OFF);
    click("u");
    CHECK(login_mode(w) == LOGIN_PICK && w->login->n == 2);
    eval("u.value + p.value + log", "");
    CHECK(!secret_stand_in.asked);
    key("ArrowDown");
    key("ArrowDown");
    w->login->since -= 1000;
    key("Enter");
    CHECK(login_mode(w) == LOGIN_OFF && secret_stand_in.asked == 1);
    CHECK_STR(str_c(secret_stand_in.why), S("fill the password for example.com"));
    eval("u.value + ' ' + p.value + ' ' + log", "ann a1 input,change,input,change");
    click("p");
    control(LC_ROW + 1);
    eval("u.value + ' ' + p.value", "bob b1");
    CHECK(secret_stand_in.asked == 1);
    click("u");
    key("Escape");
    CHECK(login_mode(w) == LOGIN_OFF);
    eval("u.value='';void u.focus()", "undefined");
    click("u");
    win_insert_text(w, S("B"));
    settle();
    CHECK(login_mode(w) == LOGIN_PICK && w->login->n == 1);
    win_insert_text(w, S("x"));
    settle();
    CHECK(login_mode(w) == LOGIN_OFF);
    win_command(w, CMD_FILL_PASSWORD);
    settle();
    CHECK(login_mode(w) == LOGIN_PICK && w->login->sel == LC_ROW);
    control(LC_MORE);
    CHECK_STR(str_c(win_tab(w)->url), S("about:passwords"));
    win_open(w, S("about:blank"), true, -1);
    settle();
}

/**
 * A password that the field would cut off is not filled, and the message says so.
 * @return (void)
 */
static void too_long(void) {
    fresh();
    vault_put(S(SITE), S("ann"), S("a long one"));
    ((Login*)vault_at(0))->used = 1;
    load(FORM(STAYS, "<input id=u><input id=p type=password maxlength=8>"), SITE "/");
    click("p");
    control(LC_ROW);
    eval("u.value + p.value", "ann");
    CHECK(strstr(w->toast.text, "longer than this field takes"));
    CHECK(vault_at(0)->used == 1);
}

/**
 * The time-out of the lock, and a user who does not prove who it is.
 * @return (void)
 */
static void locks(void) {
    fresh();
    vault_put(S(SITE), S("ann"), S("a1"));
    load(FORM(STAYS, FIELDS), SITE "/");
    secret_stand_in.owner = false;
    click("u");
    control(LC_ROW);
    CHECK(secret_stand_in.asked == 1);
    eval("u.value + p.value", "");
    secret_stand_in.owner = true;
    click("p");
    control(LC_ROW);
    eval("p.value", "a1");
    vault_lock();
    eval("p.value=''", "");
    click("p");
    control(LC_ROW);
    CHECK(secret_stand_in.asked == 3);
    const f64 was                         = vault_limits[app.prof.set.vault_lock];
    vault_limits[app.prof.set.vault_lock] = 5;
    os_sleep(8);
    click("p");
    control(LC_ROW);
    CHECK(secret_stand_in.asked == 4);
    vault_limits[app.prof.set.vault_lock] = was;
}

/**
 * Nothing for any origin but the one it was saved on, however much it looks like that.
 * @return (void)
 */
static void elsewhere(void) {
    static const char* const others[] = {
        "http://example.com/",      "https://example.com:8443/",
        "https://www.example.com/", "https://example.com.evil.test/",
        "https://examp1e.com/",     "https://ex\xD0\xB0mple.com/",
        "https://example.co/",      "https://example.com@evil.test/"};
    fresh();
    vault_put(S(SITE), S("ann"), S("a1"));
    for (size_t i = 0; i < ARRAY_LEN(others); i++) {
        load(FORM(STAYS, FIELDS), others[i]);
        click("u");
        CHECK(login_mode(w) == LOGIN_OFF);
        win_toast(w, "", 0);
        login_seek(w);
        CHECK(login_mode(w) == LOGIN_OFF && strstr(w->toast.text, "No password is saved for "));
        CHECK(!i == (strstr(w->toast.text, "only for its encrypted pages") != NULL));
        if (i == 5)
            CHECK(strstr(w->toast.text, "xn--exmple-4nf.com") != NULL);
    }
    vault_put(S("http://old.example:81"), S("ann"), S("a1"));
    load(FORM(STAYS, FIELDS), "https://old.example:81/");
    login_seek(w);
    CHECK(login_mode(w) == LOGIN_OFF && strstr(w->toast.text, "for old.example:81"));
    load(FORM("action='http://example.com/in'", FIELDS), SITE "/");
    login_seek(w);
    CHECK(login_mode(w) == LOGIN_OFF && strstr(w->toast.text, "without encryption"));
    load("<p>nothing to fill", SITE "/");
    login_seek(w);
    CHECK_STR(str_c(w->toast.text), S("No sign-in form was found on this page"));
    CHECK(!secret_stand_in.asked);
}

/**
 * What was saved when a site had no encryption is offered on its encrypted pages, and moves there
 * once it has worked, if the user wants.
 * @return (void)
 */
static void upgrades(void) {
    static const char was[] = "http://old.example", now[] = "https://old.example";
    fresh();
    vault_put(str_c(was), S("ann"), S("a1"));
    CHECK(vault_unlock("test"));
    CHECK(vault_edit(vault_at(0)->id, str_c(was), S("ann"), S("a1"), S("a note"), NULL));
    vault_put(str_c(was), S("bob"), S("b1"));
    vault_put(str_c(now), S("bob"), S("b2"));
    load(FORM(GOES, FIELDS), "https://old.example/");
    click("u");
    CHECK(login_mode(w) == LOGIN_PICK && w->login->n == 2);
    Buf b = {0};
    login_name(w, LC_ROW + 1, &b);
    CHECK_STR(buf_str(&b), S("Fill password of ann, saved without encryption"));
    buf_free(&b);
    control(LC_ROW + 1);
    eval("u.value + p.value", "anna1");
    click("go");
    settle();
    settle();
    CHECK(login_mode(w) == LOGIN_SAVE && login_offer(w)->from);
    login_name(w, LC_NONE, &b);
    CHECK_STR(buf_str(&b), S("Move the password of ann to the encrypted site of old.example?"));
    buf_free(&b);
    has(now, "ann", NULL);
    secret_stand_in.state = SECRET_DENIED;
    control(LC_SAVE);
    CHECK(login_mode(w) == LOGIN_SAVE);
    secret_stand_in.state = SECRET_OK;
    control(LC_SAVE);
    has(now, "ann", "a1");
    has(was, "ann", NULL);
    has(was, "bob", "b1");
    has(now, "bob", "b2");
    LoginSecret s;
    const Login* l[2];
    CHECK(vault_for(str_c(now), l, 2) == 2 && vault_secret(l[0]->id, &s));
    CHECK_STR(s.note, S("a note"));
    login_secret_free(&s);
    CHECK(!vault_upgrade(l[0]->id));
    sign_in(FORM(GOES, FIELDS), "https://old.example/", "bob", "b2");
    CHECK(login_mode(w) == LOGIN_OFF);
    fresh();
    vault_put(str_c(was), S("ann"), S("a1"));
    sign_in(FORM(GOES, FIELDS), "https://old.example/", "ann", "other");
    CHECK(login_mode(w) == LOGIN_SAVE && !login_offer(w)->from);
    control(LC_SAVE);
    has(was, "ann", "a1");
    has(now, "ann", "other");
}

/**
 * The note that says why a form is not sent is not covered by the list, and goes when the form is
 * filled in.
 * @return (void)
 */
static void not_sent(void) {
    fresh();
    vault_put(S(SITE), S("ann"), S("a1"));
    load(FORM(STAYS, "<input id=u autocomplete=username required><input id=p type=password>"),
         SITE "/");
    click("go");
    CHECK(page_tells(win_tab(w)->page) && login_mode(w) == LOGIN_OFF);
    click("u");
    CHECK(!page_tells(win_tab(w)->page) && login_mode(w) == LOGIN_PICK);
    login_show(w, LOGIN_OFF);
    click("go");
    CHECK(page_tells(win_tab(w)->page));
    win_command(w, CMD_FILL_PASSWORD);
    settle();
    CHECK(login_mode(w) == LOGIN_PICK);
    control(LC_ROW);
    eval("u.value + p.value", "anna1");
    CHECK(!page_tells(win_tab(w)->page));
}

/**
 * Pages that change under the card: what the user picked is not typed where they do not see it.
 * @return (void)
 */
static void hostile(void) {
    static const char* const tricks[] = {
        "f.insertAdjacentHTML('afterend','<div style=\"position:fixed;inset:0;background:red\">')",
        "p.style.opacity=0",
        "p.style.cssText='position:fixed;left:-900px'",
        "p.style.clipPath='inset(50%)'",
        "p.type='text'",
        "p.replaceWith(p.cloneNode())",
        "f.remove()"};
    fresh();
    vault_put(S(SITE), S("ann"), S("a1"));
    for (size_t i = 0; i < ARRAY_LEN(tricks); i++) {
        load(FORM(STAYS, FIELDS), SITE "/");
        click("u");
        CHECK(login_mode(w) == LOGIN_PICK);
        w->login->since -= 1000;
        Buf b = {0};
        page_eval(win_tab(w)->page, str_c(tricks[i]), &b);
        buf_free(&b);
        login_press(w, LC_ROW);
        eval("[...document.querySelectorAll('input')].some(e => /a1/.test(e.value))", "false");
        CHECK(!strstr(w->toast.text, "Password filled"));
        settle();
    }
    load(FORM(STAYS, FIELDS), SITE "/");
    click("u");
    w->login->since -= 1000;
    eval("f.style.marginTop='200px'", "200px");
    page_run(win_tab(w)->page, 100);
    settle();
    CHECK(login_mode(w) == LOGIN_PICK);
    login_press(w, LC_ROW);
    eval("u.value + p.value", "");
    control(LC_ROW);
    eval("u.value + p.value", "anna1");
    load("<style>body{margin:40px}</style><iframe id=i width=400 height=200 srcdoc=\"" FIELDS
         "\"></iframe>",
         "https://evil.example/");
    click("i");
    CHECK(login_mode(w) == LOGIN_OFF);
}

/**
 * A new password as the settings and the page want it, which is kept as soon as it is filled.
 * @return (void)
 */
static void made(void) {
    fresh();
    app.prof.set.gen_length = 24;
    app.prof.set.gen_kinds  = GEN_LOWER | GEN_DIGIT;
    load(FORM(GOES, "<input id=u autocomplete=username><input id=p type=password "
                    "autocomplete=new-password><input id=q type=password>"),
         SITE "/");
    click("p");
    CHECK(login_mode(w) == LOGIN_PICK && !w->login->n);
    control(LC_MADE);
    eval("p.value === q.value && /^[a-z0-9-]{24,}$/.test(p.value)", "true");
    CHECK(vault_count() == 1);
    click("u");
    win_insert_text(w, S("ann"));
    settle();
    click("go");
    settle();
    settle();
    CHECK(login_mode(w) == LOGIN_OFF && vault_count() == 1);
    CHECK_STR(str_c(vault_at(0)->user), S("ann"));
    load(FORM(GOES, "<input id=u><input id=p type=password autocomplete=new-password maxlength=10 "
                    "passwordrules='required: upper'>"),
         SITE "/");
    click("p");
    control(LC_MADE);
    eval("p.value.length === 10 && /[A-Z]/.test(p.value)", "true");
    app.prof.set.gen_length = 20;
    app.prof.set.gen_kinds  = GEN_ALL;
}

/**
 * More accounts than a low window has room for: those used last, and how many are not on show.
 * @return (void)
 */
static void many(void) {
    fresh();
    for (int i = 0; i < 9; i++) {
        char user[8];
        snprintf(user, sizeof user, "ann%d", i);
        vault_put(S(SITE), str_c(user), S("a1"));
    }
    load(FORM(STAYS, FIELDS), SITE "/");
    click("p");
    CHECK(w->login->n == PICK_MAX && w->login->rows == PICK_MAX && w->login->more == 3);
    win_resize(w, 500, 320, 1);
    settle();
    click("p");
    CHECK(login_mode(w) == LOGIN_PICK && w->login->rows < PICK_MAX && w->login->rows > 0);
    const Rect box = login_rect(w, LC_NONE), more = login_rect(w, LC_MORE);
    CHECK(box.y >= w->g.page.y && box.y + box.h <= w->g.page.y + w->g.page.h);
    CHECK(!rect_empty(more) && rect_empty(login_rect(w, LC_ROW + PICK_MAX - 1)));
    key("ArrowUp");
    CHECK(w->login->sel == LC_MORE);
    key("ArrowUp");
    CHECK(w->login->sel == LC_ROW + w->login->rows - 1);
    win_resize(w, 1200, 800, 1);
    settle();
}

/**
 * What is copied with the keys from a shown password goes the way of the button that copies it.
 * @return (void)
 */
static void copied(void) {
    Buf clip = {0};
    fresh();
    plat_clip_write(S("before"));
    vault_put(S(SITE), S("ann"), S("a1"));
    win_open(w, S("about:passwords"), true, -1);
    settle();
    page_run(win_tab(w)->page, 2000);
    win_focus(w, FOCUS_PAGE);
    eval("void document.querySelector('[data-do=edit]').click()", "undefined");
    page_run(win_tab(w)->page, 500);
    eval("void document.querySelector('.pass').select()", "undefined");
    win_edit(w, "copy");
    CHECK(!secret_stand_in.clip.n);
    eval("void document.querySelector('[data-do=show]').click()", "undefined");
    page_run(win_tab(w)->page, 500);
    eval("{const e=document.querySelector('.pass');e.focus();void e.select()}", "undefined");
    win_edit(w, "copy");
    CHECK_STR(buf_str(&secret_stand_in.clip), S("a1"));
    CHECK(strstr(w->toast.text, "cleared in 45 seconds"));
    CHECK(plat_clip_read(&clip));
    CHECK_STR(buf_str(&clip), S("before"));
    eval("{const e=document.querySelector('.user');e.focus();void e.select()}", "undefined");
    win_edit(w, "copy");
    clip.n = 0;
    CHECK(plat_clip_read(&clip));
    CHECK_STR(buf_str(&clip), S("ann"));
    buf_free(&clip);
    win_open(w, S("about:blank"), true, -1);
    settle();
}

/**
 * Tabs that go take what was typed in them along, and the card belongs to its tab.
 * @return (void)
 */
static void tabs(void) {
    fresh();
    sign_in(FORM(GOES, FIELDS), SITE "/", "ann", "pw");
    CHECK(login_mode(w) == LOGIN_SAVE);
    Tab* t = win_tab(w);
    win_open(w, S("about:blank"), true, -1);
    settle();
    CHECK(login_mode(w) == LOGIN_OFF && rect_empty(login_rect(w, LC_SAVE)) && t->offer);
    win_close_tab(w, w->active);
    settle();
    CHECK(win_tab(w) == t && login_mode(w) == LOGIN_SAVE);
    win_command(w, CMD_REGION_NEXT);
    while (w->focus != FOCUS_PAGE && access_at(w).kind != H_LOGIN)
        win_command(w, CMD_REGION_NEXT);
    CHECK(access_at(w).kind == H_LOGIN && access_at(w).i == LC_SAVE);
    w->login->since -= 1000;
    win_edit(w, "insertNewline");
    settle();
    CHECK(login_mode(w) == LOGIN_OFF && w->focus == FOCUS_PAGE);
    has(SITE, "ann", "pw");
    sign_in(FORM(GOES, FIELDS), SITE "/", "zoe", "pw");
    t->offer->at -= 6e5;
    settle();
    CHECK(login_mode(w) == LOGIN_OFF && !t->offer);
}

/**
 * Test the shell with the real engine and a vault in memory.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    bool busy;
    if (!scratch_new(dir, "cblogin"))
        return 1;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    w = app.wins.p[0];
    win_resize(w, 1200, 800, 1);
    win_set_key(w, true);
    win_open(w, S("about:blank"), true, -1);
    settle();
    login_sure_ms = 0;
    offers();
    nameless();
    two_steps();
    not_yet();
    alone();
    warned();
    changed();
    refrains();
    refused();
    fills();
    too_long();
    locks();
    elsewhere();
    upgrades();
    not_sent();
    hostile();
    made();
    many();
    copied();
    tabs();
    app_free();
    secret_free(&secret_stand_in.data);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
