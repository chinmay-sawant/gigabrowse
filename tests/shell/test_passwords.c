#include "../../src/shell/pages_priv.h"
#include "../../src/shell/vault.h"
#include "../scratch.h"
#include "../test.h"
#include <stdio.h>

#define NAMES "[...document.querySelectorAll('.row .name')].map(e=>e.textContent).join('|')"
#define TOAST "document.querySelector('#toast span').textContent"

static Page* page;
static ScratchPath dir;

/**
 * Build one of our own pages (PageHost.build_page).
 * @param ud (void*)
 * @param p (Page*)
 * @param d (Document*)
 * @param url (Str)
 * @param err (Str)
 * @return (bool)
 */
static bool build(void* ud, Page* p, Document* d, Str url, Str err) {
    return pages_build(&app.prof, p, d, url);
}

/**
 * Check the result of a script as text.
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(const char* js, const char* want) {
    Buf b = {0};
    page_eval(page, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Open a page of ours.
 * @param url (const char*)
 * @return (void)
 */
static void open_page(const char* url) {
    page_navigate(page, str_c(url));
    page_run(page, 3000);
}

/**
 * Click the first element that a selector finds.
 * @param sel (const char*)
 * @return (void)
 */
static void click(const char* sel) {
    Buf b = {0};
    buf_printf(&b, "void document.querySelector('%s').click()%c", sel, 0);
    eval(b.p, "undefined");
    buf_free(&b);
    page_run(page, 1000);
}

/**
 * Type a text into the field that a selector finds, in place of what is there.
 * @param sel (const char*)
 * @param s (const char*)
 * @return (void)
 */
static void type(const char* sel, const char* s) {
    Buf b = {0};
    buf_printf(&b, "{const e=document.querySelector('%s');e.value='';void e.focus()}%c", sel, 0);
    eval(b.p, "undefined");
    buf_free(&b);
    KeyInfo k = {.key = str_c("a"), .code = str_c("KeyA")};
    page_key(page, &k, true);
    page_insert_text(page, str_c(s), false);
    page_key(page, &k, false);
    page_run(page, 1000);
}

/**
 * Press a key and let it go.
 * @param name (const char*)
 * @return (void)
 */
static void press(const char* name) {
    KeyInfo k = {.key = str_c(name), .code = str_c(name)};
    page_key(page, &k, true);
    page_key(page, &k, false);
    page_run(page, 1000);
}

/**
 * Fill in the fields of an open form and save it.
 * @param site (const char*)
 * @param user (const char*)
 * @param pass (const char*)
 * @return (void)
 */
static void enter(const char* site, const char* user, const char* pass) {
    type(".site", site);
    type(".user", user);
    type(".pass", pass);
    click("[data-do=save]");
}

/**
 * Start again with some logins.
 * @return (void)
 */
static void fresh(void) {
    vault_open(dir);
    secret_free(&secret_stand_in.data);
    secret_free(&secret_stand_in.clip);
    secret_stand_in = (SecretStandIn){.owner = true};
    CHECK(vault_put(S("https://alpha.test"), S("ann"), S("rQ7!kPz03mWx")));
    CHECK(vault_put(S("https://beta.test"), S("ann"), S("rQ7!kPz03mWx")));
    CHECK(vault_put(S("http://gamma.test:81"), S("<b>bob"), S("sunshine")));
    open_page("about:passwords");
}

/**
 * Search, the filters for what ought to be changed, and what is said without any.
 * @return (void)
 */
static void finding(void) {
    fresh();
    eval(NAMES, "alpha.test|beta.test|http://gamma.test:81");
    eval("document.querySelectorAll('.row b').length", "0");
    CHECK(!secret_stand_in.asked);
    type("#search", "bob");
    eval(NAMES, "http://gamma.test:81");
    type("#search", "test ann");
    eval(NAMES, "alpha.test|beta.test");
    type("#search", "nobody");
    eval("list.textContent", "No password matches.");
    open_page("about:passwords?q=beta");
    eval(NAMES, "beta.test");
    open_page("about:passwords");
    eval("found.textContent", "1 is easy to guess2 are used on several sites");
    click("[data-do=weak]");
    eval(NAMES, "http://gamma.test:81");
    click("[data-do=reused]");
    eval(NAMES, "alpha.test|beta.test");
    eval("document.querySelector('.fault').textContent", "Used on 1 other site");
    click("[data-do=all]");
    eval(NAMES, "alpha.test|beta.test|http://gamma.test:81");
    CHECK(vault_put(S("https://delta.test"), S("ann"), S("x")));
    passwords_refresh(page);
    eval(NAMES, "alpha.test|beta.test|delta.test|http://gamma.test:81");
    vault_never(S("https://never.test"), true);
    passwords_refresh(page);
    eval("document.querySelector('h2').textContent", "Never saved for");
    click("[data-do=ask]");
    const char* const* sites;
    CHECK(!vault_nevers(&sites));
    secret_stand_in.state = SECRET_DENIED;
    vault_open(dir);
    open_page("about:passwords");
    eval("document.querySelector('.dim').textContent.slice(0, 18)", "The system did not");
    secret_stand_in.state = SECRET_OK;
    click("[data-do=again]");
    eval(NAMES, "alpha.test|beta.test|delta.test|http://gamma.test:81");
}

/**
 * Copying asks for the owner once, and puts the password where it goes away again.
 * @return (void)
 */
static void copying(void) {
    fresh();
    click("[data-do=user]");
    CHECK_STR(buf_str(&secret_stand_in.clip), S("ann"));
    secret_stand_in.owner = false;
    click("[data-do=copy]");
    CHECK_STR(buf_str(&secret_stand_in.clip), S("ann"));
    eval(TOAST, "The password stays locked");
    CHECK_STR(str_c(secret_stand_in.why), S("copy the password for alpha.test"));
    secret_stand_in.owner = true;
    click("[data-do=copy]");
    CHECK_STR(buf_str(&secret_stand_in.clip), S("rQ7!kPz03mWx"));
    eval(TOAST, "Password copied. The clipboard is cleared in 45 seconds");
    click("[data-do=copy]");
    CHECK(secret_stand_in.asked == 2);
    click("[data-do=lock]");
    CHECK(vault_locked());
    vault_close();
    CHECK(!secret_stand_in.clip.n);
}

/**
 * Change a login in place, add one, and what is refused.
 * @return (void)
 */
static void editing(void) {
    fresh();
    secret_stand_in.owner = false;
    click("[data-do=edit]");
    eval("!!document.querySelector('.edit')", "false");
    secret_stand_in.owner = true;
    click("[data-do=edit]");
    eval("document.querySelector('.pass').type + document.querySelector('.pass').value.length",
         "password12");
    click("[data-do=show]");
    eval("document.querySelector('.pass').type + document.activeElement.className", "textpass");
    vault_lock();
    passwords_refresh(page);
    eval("document.querySelector('.pass').type", "password");
    secret_stand_in.owner = false;
    click("[data-do=show]");
    eval("document.querySelector('.pass').type", "password");
    enter("alpha.test", "eve", "new");
    eval("document.querySelector('.bad').textContent", "Not saved: the passwords are locked.");
    secret_stand_in.owner = true;
    enter("not a site", "eve", "new");
    eval("document.querySelector('.bad').textContent", "This is not the address of a site.");
    enter("beta.test", "ann", "new");
    eval("document.querySelector('.bad').textContent",
         "There is a password for this name already.");
    enter("alpha.test", "eve", "");
    eval("document.querySelector('.bad').textContent", "The password is missing.");
    type(".about", "one");
    press("Escape");
    eval("!!document.querySelector('.edit')", "false");
    CHECK(vault_count() == 3);
    click("[data-do=edit]");
    eval("document.querySelector('.about').value='two\\nlines';''", "");
    enter("ALPHA.test/login?x", "eve", "new one");
    eval("document.activeElement.textContent", "alpha.test");
    const Login* l = NULL;
    LoginSecret s;
    CHECK(vault_count() == 3 && vault_for(S("https://alpha.test"), &l, 1) == 1);
    if (!l)
        return;
    CHECK_STR(str_c(l->user), S("eve"));
    CHECK(vault_secret(l->id, &s));
    CHECK_STR(s.pass, S("new one"));
    CHECK_STR(s.old, S("rQ7!kPz03mWx"));
    CHECK_STR(s.note, S("two\nlines"));
    login_secret_free(&s);
    click("[data-do=edit]");
    click("[data-do=older]");
    CHECK_STR(buf_str(&secret_stand_in.clip), S("rQ7!kPz03mWx"));
    click("[data-do=make]");
    eval("document.querySelector('.pass').type + (document.querySelector('.pass').value.length > "
         "19)",
         "texttrue");
    click("[data-do=cancel]");
    click("[data-do=add]");
    enter("http://old.test:8080/x", "zoe", "plain");
    CHECK(vault_for(S("http://old.test:8080"), &l, 1) == 1);
}

/**
 * Remove with Undo, one and several.
 * @return (void)
 */
static void removing(void) {
    fresh();
    click("[data-do=del]");
    eval(NAMES, "beta.test|http://gamma.test:81");
    eval(TOAST, "Removed the password for \xE2\x80\x9C"
                "alpha.test\xE2\x80\x9D");
    click("[data-do=del]");
    eval(TOAST, "Removed 2 passwords");
    CHECK(vault_count() == 1 && str_find(buf_str(&secret_stand_in.data), S("alpha")) < 0);
    click("[data-do=undo]");
    eval(NAMES, "alpha.test|beta.test|http://gamma.test:81");
    CHECK(!vault_undo());
    secret_stand_in.state = SECRET_DENIED;
    click("[data-do=del]");
    CHECK(vault_count() == 3);
    secret_stand_in.state = SECRET_OK;
    click("[data-do=del]");
    secret_stand_in.state = SECRET_DENIED;
    click("[data-do=undo]");
    eval(TOAST, "The password store refused to bring this back");
    secret_stand_in.state = SECRET_OK;
    click("[data-do=undo]");
    eval(NAMES, "alpha.test|beta.test|http://gamma.test:81");
    CHECK(vault_count() == 3);
}

/**
 * Write a file into the folder of the test.
 * @param name (const char*)
 * @param s (Str)
 * @param path (ScratchPath) gets its path
 * @return (void)
 */
static void put_file(const char* name, Str s, ScratchPath path) {
    snprintf(path, sizeof(ScratchPath), "%s/%s", dir, name);
    FILE* f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        fwrite(s.p, 1, s.n, f);
        fclose(f);
    }
}

/**
 * Files in: what the page says of them, and that only the one that was read is deleted.
 * @return (void)
 */
static void importing(void) {
    ScratchPath path, other;
    PassImport r;
    fresh();
    put_file("in.csv",
             S("name,url,username,password,note\nA,https://alpha.test/x,ann,rQ7!kPz03mWx,\n"
               "B,https://beta.test/,ann,different,\nN,https://new.test/a,joe,\"p,\"\"w\",hi\n"
               "no site,,joe,pw,\nno password,https://new.test,sue,,\n"),
             path);
    passwords_read(str_c(path), &r);
    CHECK(r.state == PASS_READ && r.n.added == 1 && r.n.known == 1 && r.n.differ == 1);
    CHECK(r.n.no_site == 1 && r.n.no_pass == 1);
    passwords_refresh(page);
    eval(NAMES, "alpha.test|beta.test|http://gamma.test:81|new.test");
    put_file("other.csv", S("x"), other);
    CHECK(os_rename(other, path));
    CHECK(!passwords_shred() && os_exists(path));
    CHECK(!passwords_shred());
    put_file("in.csv", S("url,password\nhttps://z.test,1\n"), path);
    passwords_read(str_c(path), &r);
    CHECK(r.n.added == 1 && passwords_shred() && !os_exists(path));
    put_file("in.csv", S("\x89PNG\r\n\x1a\n and nothing that is a table"), path);
    passwords_read(str_c(path), &r);
    CHECK(r.state == PASS_UNREADABLE && !passwords_shred() && os_exists(path));
    os_remove(path);
    passwords_read(str_c(dir), &r);
    CHECK(r.state == PASS_UNREADABLE);
    passwords_read(S("/nowhere/at/all"), &r);
    CHECK(r.state == PASS_UNREADABLE);
    open_page("about:import");
    eval("passwords.textContent + document.querySelectorAll('table tr').length", "Passwords5");
    click("a[href*=csv]");
    eval("document.querySelector('h1').textContent", "Import From Another Browser");
    click("a[href*=csv]");
    open_page("about:import?csv=1&shred=1");
    eval("document.querySelector('h1').textContent", "Import From Another Browser");
}

/**
 * Files out: only for the owner, only for the user's eyes, and complete.
 * @return (void)
 */
static void exporting(void) {
    ScratchPath path;
    PassImport r;
    fresh();
    snprintf(path, sizeof path, "%s/out.csv", dir);
    CHECK(!passwords_write(path) && !os_exists(path));
    secret_stand_in.owner = false;
    click("[data-do=export]");
    eval(TOAST, "The passwords stay locked");
    CHECK(vault_locked());
    secret_stand_in.owner = true;
    CHECK(vault_unlock("test"));
    const int asked = secret_stand_in.asked;
    click("[data-do=export]");
    CHECK(secret_stand_in.asked == asked + 1);
    CHECK(passwords_write(path) && scratch_private(path));
    vault_open(dir);
    secret_free(&secret_stand_in.data);
    passwords_read(str_c(path), &r);
    CHECK(r.n.added == 3 && vault_count() == 3 && passwords_shred());
    CHECK(vault_unlock("test"));
    CHECK(!passwords_write("/nowhere/at/all.csv"));
}

/**
 * The settings, by clicks on their page, and that no address from elsewhere changes them.
 * @return (void)
 */
static void settings(void) {
    static const struct {
        const char *key, *value;
    } all[] = {{"pwoffer", "0"}, {"pwlock", "3"},   {"pwlength", "32"}, {"pwkinds", "7"},
               {"pwplain", "1"}, {"spelling", "0"}, {"fillkeep", "0"},  {"fillin", "0"}};

    const Settings* s = &app.prof.set;
    open_page("about:settings?pwoffer=0&pwlock=3");
    CHECK(s->vault_offer && s->vault_lock == 1);
    open_page("about:settings?spelling=0&fillin=0&fillkeep=0");
    CHECK(s->spelling && s->autofill && s->autofill_keep);
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        char sel[60];
        snprintf(sel, sizeof sel, "a[href*=\"%s=%s\"]", all[i].key, all[i].value);
        open_page("about:settings");
        click(sel);
        page_run(page, 1000);
    }
    CHECK(!s->vault_offer && s->vault_lock == 3 && s->gen_length == 32);
    CHECK(s->gen_kinds == (GEN_ALL & ~GEN_SYMBOL) && s->gen_plain);
    CHECK(!s->spelling && !s->autofill && !s->autofill_keep);
    const Settings was = *s;
    bool busy;
    profile_close(&app.prof);
    CHECK(profile_open(&app.prof, dir, &busy));
    CHECK(s->vault_offer == was.vault_offer && s->vault_lock == was.vault_lock);
    CHECK(s->gen_length == was.gen_length && s->gen_kinds == was.gen_kinds && s->gen_plain);
    CHECK(!s->spelling && !s->autofill && !s->autofill_keep);
}

/**
 * Test the pages against a profile in a folder of its own.
 * @return (int)
 */
int main(void) {
    bool busy;
    CHECK(scratch_new(dir, "browser-test"));
    app = (App){0};
    CHECK(profile_open(&app.prof, dir, &busy));
    app.b = browser_new(&(BrowserConfig){0});
    page  = page_new(app.b, &(PageHost){.build_page = build}, 900, 700, 1);
    finding();
    copying();
    editing();
    removing();
    importing();
    exporting();
    settings();
    page_free(page);
    browser_free(app.b);
    app.b = NULL;
    profile_close(&app.prof);
    secret_free(&secret_stand_in.data);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
