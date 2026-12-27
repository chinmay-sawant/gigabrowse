#include "pages_priv.h"
#include "vault.h"
#include "window_priv.h"
#include "os.h"
#include "otp.h"
#include <stdio.h>

static struct {
    char* path;
    u64 id;
} read_last;

/**
 * Append the passwords to about:settings.
 * @param p (Profile*)
 * @param o (Doc*)
 * @return (void)
 */
void passwords_settings(Profile* p, Doc* o) {
    static const int lengths[]       = {12, 16, 20, 24, 32};
    static const char *const after[] = {"After 1 Minute", "After 5 Minutes", "After an Hour",
                                        "When You Quit"},
                             *const labels[] = {"12", "16", "20", "24", "32"},
                             *const kinds[]  = {"Letters", "Letters and Digits", "Symbols Too"};
    static const u8 kind_sets[] = {GEN_LOWER | GEN_UPPER, GEN_LOWER | GEN_UPPER | GEN_DIGIT,
                                   GEN_ALL};
    const Settings* set         = &p->set;
    const char* part            = "passwords";
    el_set(say(o->main, T_h2, NULL, S("Passwords")), A_id, str_c(part));
    Element* s = setting(o, "Offer to save passwords");
    choice_at(s, part, "pwoffer", 1, set->vault_offer, "On");
    choice_at(s, part, "pwoffer", 0, !set->vault_offer, "Off");
    s = setting(o, "Lock them again");
    for (int i = 0; i < (int)ARRAY_LEN(after); i++)
        choice_at(s, part, "pwlock", i, set->vault_lock == i, after[i]);
    s = setting(o, "Length of new passwords");
    for (size_t i = 0; i < ARRAY_LEN(lengths); i++)
        choice_at(s, part, "pwlength", lengths[i], set->gen_length == lengths[i], labels[i]);
    s = setting(o, "New passwords contain");
    for (size_t i = 0; i < ARRAY_LEN(kinds); i++)
        choice_at(s, part, "pwkinds", kind_sets[i], set->gen_kinds == kind_sets[i], kinds[i]);
    s = setting(o, "Characters that look alike, such as l and 1");
    choice_at(s, part, "pwplain", 0, !set->gen_plain, "Avoid");
    choice_at(s, part, "pwplain", 1, set->gen_plain, "Allow");
    Element* r    = add(o->main, T_div, "set");
    Element* what = say(r, T_span, "what", S("Saved passwords"));
    if (*os_brand.vault) {
        Buf b = {0};
        buf_printf(&b, tr("Kept %s."), tr(os_brand.vault));
        if (*os_brand.owner)
            buf_printf(&b, tr(" %s unlocks them."), tr(os_brand.owner));
        say(what, T_span, "sub", buf_str(&b));
        buf_free(&b);
    }
    link_to(r, "btn alt", S("about:passwords"), S("Show"));
}

/**
 * Take over the settings of passwords that the URL of the settings page changes.
 * @param p (Profile*)
 * @param q (const Query*)
 * @return (void)
 */
void passwords_set(Profile* p, const Query* q) {
    Str v;
    if ((v = query_get(q, "pwoffer")).n)
        p->set.vault_offer = atoi(v.p) != 0;
    if ((v = query_get(q, "pwlock")).n)
        p->set.vault_lock = (u8)CLAMP(atoi(v.p), 0, 3);
    if ((v = query_get(q, "pwlength")).n)
        p->set.gen_length = (u8)CLAMP(atoi(v.p), GEN_LEAST, GEN_MOST);
    if ((v = query_get(q, "pwkinds")).n)
        p->set.gen_kinds = (u8)CLAMP(atoi(v.p), GEN_LOWER, GEN_ALL);
    if ((v = query_get(q, "pwplain")).n)
        p->set.gen_plain = atoi(v.p) != 0;
}

/**
 * Read a file with a limit.
 * @param path (const char*)
 * @param out (Buf*)
 * @param is (OsStat*)
 * @return (bool)
 */
static bool read_file(const char* path, Buf* out, OsStat* is) {
    enum { FILE_MAX = 32 << 20 };

    const int fd = os_open(path, OS_READ);
    bool ok      = fd >= 0 && os_stat_fd(fd, is) && is->file && is->size <= (u64)FILE_MAX;
    if (ok) {
        const size_t size = (size_t)is->size;
        ptrdiff_t n       = 0;
        buf_reserve(out, size + 1);
        while (out->n < size && (n = os_read(fd, out->p + out->n, size - out->n)) > 0)
            out->n += (size_t)n;
        ok = n >= 0;
    }
    if (fd >= 0)
        os_close(fd);
    return ok;
}

/**
 * Import the passwords of a file that another browser has exported.
 * @param path (Str)
 * @param out (PassImport*)
 * @return (void)
 */
void passwords_read(Str path, PassImport* out) {
    char* file  = str_dupz(path);
    OsStat is   = {0};
    Buf table   = {0};
    CsvLogins c = {0};
    *out        = (PassImport){.state = PASS_UNREADABLE};
    if (read_file(file, &table, &is) && csv_read(&table, &c)) {
        out->others    = c.others;
        out->code_keys = c.code_keys;
        out->over      = c.over;
        out->state     = vault_add(c.rows.p, c.rows.n, &out->n) ? PASS_READ : PASS_REFUSED;
        free(read_last.path);
        read_last.path = file;
        read_last.id   = is.id;
        file           = NULL;
        pages_touch(LIB_PASSWORDS);
    }
    csv_free(&c);
    secret_free(&table);
    free(file);
}

/**
 * Delete the file that was imported last, if it is still that one.
 * @return (bool)
 */
bool passwords_shred(void) {
    OsStat is;
    const int fd = read_last.path ? os_open(read_last.path, OS_READ | OS_NOFOLLOW) : -1;
    bool ok      = fd >= 0 && os_stat_fd(fd, &is) && is.id && is.id == read_last.id;
    if (fd >= 0)
        os_close(fd);
    ok = ok && os_remove(read_last.path);
    free(read_last.path);
    read_last.path = NULL;
    return ok;
}

/**
 * plat_open_panel callback: import the file that was chosen.
 * @param ud (void*) PassImport*
 * @param path (Str)
 * @return (void)
 */
static void on_file(void* ud, Str path) { passwords_read(path, ud); }

/**
 * Append a row with how many there are of something, unless there are none.
 * @param table (Element*)
 * @param k (const char*)
 * @param n (size_t)
 * @param what (const char*) goes on after the number
 * @return (void)
 */
static void count_row(Element* table, const char* k, size_t n, const char* what) {
    Buf b = {0};
    if (!n)
        return;
    put_count(&b, n);
    buf_puts(&b, tr_text(str_c(what)));
    fact(table, k, buf_str(&b));
    buf_free(&b);
}

/**
 * Append a button of the page about an import.
 * @param b (Element*)
 * @param cls (const char*)
 * @param key (const char*)
 * @param label (const char*)
 * @return (void)
 */
static void file_button(Element* b, const char* cls, const char* key, const char* label) {
    text(act_link(b, cls, "import", key, S("1"), S("")), str_c(label));
}

/**
 * Build the page about an import of passwords.
 * @param r (const PassImport*)
 * @param o (Doc*)
 * @return (void)
 */
void passwords_report(const PassImport* r, Doc* o) {
    Element* m = o->main;
    if (r->state != PASS_READ) {
        say(m, T_h1, NULL, S("No Passwords Were Imported"));
        say(m, T_p, NULL,
            r->state == PASS_REFUSED
                ? S("The password store of this computer did not take them.")
                : S("This file is not a table of passwords (CSV) that this browser knows."));
    } else {
        say(m, T_h1, NULL, S("Passwords Imported"));
        Element* b = add(add(m, T_table, NULL), T_tbody, NULL);
        if (!r->n.added)
            fact(b, "Added", S("None"));
        count_row(b, "Added", r->n.added, "");
        count_row(b, "Already here", r->n.known, "");
        count_row(b, "Different here", r->n.differ,
                  ". The one from the file is under Edit > Copy Previous Password");
        count_row(b, "Left out", r->n.clash, ": two other passwords for that name are here");
        count_row(b, "Left out", r->n.full + r->over, ": there is no room for more");
        count_row(b, "Left out", r->n.no_site, " without the address of a site");
        count_row(b, "Left out", r->n.no_pass, " without a password, or with one that is too long");
        count_row(b, "Left out", r->others, " that are cards, notes or identities");
        count_row(b, "One-time codes", r->n.codes, "");
        count_row(b, "One-time codes", r->code_keys,
                  " left out: they are of a kind that this browser cannot make");
        if (r->n.codes)
            say(m, T_p, "dim sub", S(OTP_WARNING));
        say(m, T_p, "after",
            S("The file is not encrypted: anyone who gets it can read every password in it. "
              "Delete it now."));
    }
    Element* b = add(m, T_p, "buttons");
    if (r->state == PASS_READ)
        file_button(b, "btn", "shred", "Delete the File");
    link_to(b, "btn alt", S("about:passwords"), S("Show Passwords"));
    file_button(b, "btn alt", "csv", "Choose Another File\xE2\x80\xA6");
}

/**
 * Do what the URL of the import page asks for with passwords, and build the page about that.
 * @param q (const Query*)
 * @param o (Doc*) with its <main>
 * @return (bool) false when it asks for something else, or nothing was chosen
 */
bool passwords_import(const Query* q, Doc* o) {
    PassImport r = {.state = PASS_NONE};
    if (query_get(q, "shred").n && read_last.path) {
        const bool ok = passwords_shred();
        say(o->main, T_h1, NULL, ok ? S("The File Is Deleted") : S("The File Was Not Deleted"));
        say(o->main, T_p, NULL,
            ok ? S("Copies of it may be in a backup or in the cloud, if its folder is.")
               : S("It was moved or changed. Look for it and delete it there."));
        link_to(add(o->main, T_p, "buttons"), "btn alt", S("about:passwords"), S("Show Passwords"));
        return true;
    }
    if (query_get(q, "csv").n && app_front())
        plat_open_panel(app_front(), false, false, S(".csv,.txt"), on_file, &r);
    if (r.state != PASS_NONE)
        passwords_report(&r, o);
    return r.state != PASS_NONE;
}

/**
 * Append to the import page how passwords get here. Other browsers encrypt their stores with keys
 * of their own, so it takes a file that they write.
 * @param o (Doc*)
 * @return (void)
 */
void passwords_offer(Doc* o) {
    static const char* const how[][2] = {
        {"Chrome", "Google Password Manager > Settings > Export passwords. Brave, Edge, Arc and "
                   "others like it have the same."},
        {"Safari", "File > Export Browsing Data to File, with only Passwords ticked. Or in the app "
                   "Passwords: File > Export All Passwords to File."},
        {"Firefox", "Open about:logins, then the menu with three dots > Export Passwords."},
        {"Bitwarden", "Tools > Export vault, with the format .csv."},
        {"1Password", "File > Export, with the format CSV."}};
    el_set(say(o->main, T_h2, NULL, S("Passwords")), A_id, S("passwords"));
    say(o->main, T_p, "dim",
        S("Other browsers encrypt their passwords, and only they can open them. Export them there "
          "to a file, choose it here, and delete it when they are here: it is not encrypted."));
    Element* r = add(o->main, T_div, "set");
    say(say(r, T_span, "what", S("A file with passwords")), T_span, "sub",
        S("A table (CSV) that one of these has exported"));
    file_button(r, "btn alt", "csv", "Choose File\xE2\x80\xA6");
    el_set(as_el(r->n.last), ATOM("aria-label"), tr_text(S("Choose a file with passwords")));
    Element* b = add(add(o->main, T_table, NULL), T_tbody, NULL);
    for (size_t i = 0; i < ARRAY_LEN(how); i++)
        fact(b, how[i][0], str_c(how[i][1]));
}

typedef struct Table {
    Buf text;
    size_t room;
    bool codes;
} Table;

/**
 * vault_each callback: append a row to the table.
 * @param ud (void*) Table*
 * @param r (const LoginRow*)
 * @return (void)
 */
static void put_row(void* ud, const LoginRow* r) {
    Table* t = ud;
    csv_put(&t->text, r, t->codes);
}

/**
 * vault_each callback: add how much room a row takes at most.
 * @param ud (void*) Table*
 * @param r (const LoginRow*)
 * @return (void)
 */
static void add_room(void* ud, const LoginRow* r) {
    Table* t = ud;
    t->room += 2 * (2 * r->url.n + r->user.n + r->pass.n + r->note.n) + 16;
    t->room += r->code.n ? 2 * r->code.n + 8 * (r->url.n + r->user.n) + 64 : 0;
    t->codes |= r->code.n > 0;
}

/**
 * Write all passwords to a file that only the user can read. It takes the place of another one only
 * once it is complete.
 * @param path (const char*)
 * @return (bool)
 */
bool passwords_write(const char* path) {
    Table t = {.room = 64};
    u64 chance;
    Buf tmp = {0};
    if (!vault_each(add_room, &t))
        return false;
    buf_reserve(&t.text, t.room);
    csv_put(&t.text, NULL, t.codes);
    bool ok = vault_each(put_row, &t);
    os_random(&chance, sizeof chance);
    buf_printf(&tmp, "%s.%llx", path, (unsigned long long)chance);
    buf_putc(&tmp, 0);
    const int fd = ok ? os_open(tmp.p, OS_WRITE | OS_CREATE | OS_NEW | OS_NOFOLLOW) : -1;
    ok           = fd >= 0 && os_write(fd, t.text.p, t.text.n);
    ok           = fd >= 0 && os_close(fd) && ok && os_rename(tmp.p, path);
    if (fd >= 0 && !ok)
        os_remove(tmp.p);
    secret_free(&t.text);
    buf_free(&tmp);
    return ok;
}

/**
 * Let the owner of the Mac export all passwords to a file.
 * @param l (Library*)
 * @return (void)
 */
void passwords_export(Library* l) {
    Buf path = {0};
    if (!vault_count()) {
        library_say(l, false, "There are no passwords to export", S(""), "");
        return;
    }
    if (!vault_prove("write all passwords to a file that is not encrypted")) {
        library_say(l, false, "The passwords stay locked", S(""), "");
        return;
    }
    if (app_front() && plat_save_panel(app_front(), "Passwords.csv", &path)) {
        buf_putc(&path, 0);
        const bool ok = passwords_write(path.p);
        library_say(l, false,
                    ok ? "Exported. The file is not encrypted: delete it as soon as you can"
                       : "The file could not be written",
                    S(""), "");
    }
    buf_free(&path);
}
