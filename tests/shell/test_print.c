#include "../../src/shell/print.h"
#include "../../src/shell/window_priv.h"
#include "../pdfread/make_pdf.h"
#include "../test.h"
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifndef POSIX_SPAWN_CLOEXEC_DEFAULT
#define POSIX_SPAWN_CLOEXEC_DEFAULT 0
#endif

static PrintJob sent;
static char sent_to[40], sent_title[80], sent_file[1024];
static Buf sent_pdf;
static bool refuse, inches;

/**
 * PrinterOps.list: two printers.
 * @param out (PrinterList*)
 * @return (bool)
 */
static bool list(PrinterList* out) {
    out->p    = xcalloc(2, sizeof *out->p);
    out->n    = 2;
    out->p[0] = (Printer){.id = str_dupz(S("one")), .name = str_dupz(S("Office"))};
    out->p[1] = (Printer){.id = str_dupz(S("two")), .name = str_dupz(S("Home")), .chosen = true};
    return true;
}

/**
 * PrinterOps.send: keep the job and what is in its file.
 * @param job (const PrintJob*)
 * @return (bool)
 */
static bool send(const PrintJob* job) {
    if (refuse)
        return false;
    sent = *job;
    snprintf(sent_to, sizeof sent_to, "%s", job->printer);
    snprintf(sent_title, sizeof sent_title, "%s", job->title);
    snprintf(sent_file, sizeof sent_file, "%s", job->file);
    sent_pdf.n = 0;
    CHECK(file_read(job->file, &sent_pdf));
    return true;
}

/**
 * PrinterOps.letter: as the test says.
 * @return (bool)
 */
static bool letter(void) { return inches; }

static const PrinterOps made_up = {.list = list, .send = send, .letter = letter};

/**
 * Return the tab in front.
 * @return (Tab*)
 */
static Tab* front(void) { return win_tab(app.wins.p[0]); }

/**
 * Let pages load and what is due happen.
 * @param rounds (int)
 * @return (void)
 */
static void rest(int rounds) {
    for (int i = 0; i < rounds; i++) {
        app_pump(4);
        win_frame(app.wins.p[0], now_ms());
        usleep(2000);
    }
}

/**
 * Show markup in the front tab.
 * @param html (Str)
 * @return (Tab*)
 */
static Tab* show(Str html) {
    Tab* t = front();
    print_close(t);
    set_z(&t->url, S("https://t.example/doc"));
    page_load_html(t->page, html, S("https://t.example/doc"));
    page_run(t->page, 3000);
    rest(3);
    return t;
}

/**
 * Check the result of a script in the page that shows.
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(const char* js, const char* want) {
    Buf b = {0};
    page_eval(front()->page, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Open the preview and wait for its sheets.
 * @return (Printing*)
 */
static Printing* preview(void) {
    win_command(app.wins.p[0], CMD_PRINT);
    CHECK(front()->print != NULL);
    for (int i = 0;
         i < 4000 && front()->print && (!front()->print->sheets.n || !front()->print->seen); i++)
        rest(1);
    return front()->print;
}

/**
 * Run a script in the preview and let it take effect.
 * @param js (const char*)
 * @return (void)
 */
static void act(const char* js) {
    Buf b = {0};
    page_eval(front()->page, str_c(js), &b);
    buf_free(&b);
    for (int i = 0; i < 100; i++) {
        rest(1);
        if (i > 3 && (!front()->print || !front()->print->stale))
            break;
    }
    rest(2);
}

/**
 * Let the file that is being written get done.
 * @return (void)
 */
static void finish(void) {
    for (int i = 0; i < 4000 && front()->print && front()->print->writing; i++)
        rest(1);
    rest(2);
}

#define FIND                                                                                       \
    "var f=n=>[...document.querySelectorAll('label')].find(l=>l.textContent.startsWith("           \
    "n)).querySelector('select,input');var tell=e=>e.dispatchEvent(new "                           \
    "Event('change',{bubbles:true}));"

#define LONG                                                                                       \
    "<!DOCTYPE html><title>A/B: long</title><style>p{height:200px;margin:0}</style><script>"       \
    "for(let i=0;i<30;i++)document.write('<p>'+i)</script>"

/**
 * Test lists of pages.
 * @return (void)
 */
static void ranges(void) {
    static const struct {
        const char *s, *want;
    } all[] = {{"", "11111"},   {" 2 ", "01000"},   {"1-2,5", "11001"}, {"4-", "00011"},
               {"-2", "11000"}, {"2 - 3", "01100"}, {"5,1", "10001"},   {"3-99", "00111"},
               {"6", NULL},     {"0", NULL},        {"-", NULL},        {"a", NULL},
               {"1-2-3", NULL}, {"3-2", NULL},      {"1,,2", NULL},     {"99999999999", NULL},
               {"1 2", NULL},   {"1;2", "11000"}};

    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        bool on[5];
        char got[6]   = {0};
        const bool ok = print_range(str_c(all[i].s), 5, on);
        for (int k = 0; k < 5; k++)
            got[k] = on[k] ? '1' : '0';
        CHECK(ok == (all[i].want != NULL));
        if (ok && all[i].want)
            CHECK_STR(str_c(got), str_c(all[i].want));
    }
}

/**
 * Test the line of the settings file, also a damaged one.
 * @return (void)
 */
static void wishes(void) {
    char line[PRINT_WISH_MAX];
    const PrintWish a = {.paper = 3, .margins = 3, .grounds = true, .margin = {1, 2.5f, 30, 4}};
    PrintWish b       = {.headers = true}, c;
    print_wish_write(&a, line);
    print_wish_read(&b, str_c(line));
    CHECK(b.paper == 3 && b.margins == 3 && b.grounds && !b.headers && b.margin[1] == 2.5f);
    c = b;
    print_wish_read(&b, S("1 2"));
    print_wish_read(&b, S(""));
    CHECK(!memcmp(&b, &c, sizeof b));
    print_wish_read(&b, S("999 9 x nan 1 -5 1e99 inf 7 8 9 10"));
    CHECK(b.margins == 3 && b.margin[0] == 0 && b.margin[1] == 500);
}

/**
 * Test what the preview shows and that its choices reach the sheets.
 * @return (void)
 */
static void choices(void) {
    Tab* t      = show(S(LONG));
    Page* web   = t->page;
    Printing* q = preview();
    CHECK(t->page != web && tab_web_page(t) == web && q->sheets.n == 6);
    eval("document.querySelectorAll('canvas').length+document.querySelector('.count').textContent",
         "66 pages");
    CHECK(q->sheets.p[0].pic && !q->sheets.p[5].pic);
    page_scroll_to(t->page, 0, 1e6f, false);
    rest(12);
    CHECK(q->sheets.p[5].pic && !q->sheets.p[0].pic);

    act(FIND "f('Pages').value='2-3';tell(f('Pages'))");
    CHECK(q->nwanted == 2 && !q->bad);
    eval("document.querySelector('.count').textContent+document.querySelectorAll('.out').length",
         "2 of 6 pages4");
    act(FIND "f('Pages').value='9';tell(f('Pages'))");
    CHECK(q->bad);
    eval("document.querySelector('.go').disabled+''", "true");
    act(FIND "f('Pages').value='';tell(f('Pages'))");
    CHECK(!q->bad && q->nwanted == 6);

    const f32 w = q->sheets.p[0].w;
    act(FIND "f('Orientation').selectedIndex=1;tell(f('Orientation'))");
    CHECK(q->sheets.p[0].h == w && q->sheets.n > 6);
    act(FIND "f('Orientation').selectedIndex=0;f('Scale').value='50';tell(f('Scale'))");
    CHECK(q->sheets.n == 3 && q->set.scale == .5f);
    act(FIND "f('Paper').selectedIndex=5;f('Scale').value='';tell(f('Paper'))");
    CHECK(roundf(q->sheets.p[0].w) == 559 && app.prof.set.print.paper == 6);
    act(FIND "f('Paper').selectedIndex=0;f('Margins').selectedIndex=3;tell(f('Paper'));"
             "f('Left').value='25,4';tell(f('Left'))");
    CHECK(q->set.margins == PRINT_MARGINS_OWN && roundf(q->set.margin[3]) == 96);
    act(FIND "f('Margins').selectedIndex=0;tell(f('Margins'))");

    win_command(app.wins.p[0], CMD_ZOOM_IN);
    CHECK(page_zoom(web) == 1 && t->print);
    act("document.querySelector('button').click()");
    CHECK(!t->print && t->page == web);
}

/**
 * Test a file: what is in it, one that cannot be written, and the message.
 * @param dir (const char*)
 * @return (void)
 */
static void saves(const char* dir) {
    Tab* t   = show(S(LONG));
    Buf path = {0}, pdf = {0};
    preview();
    buf_printf(&path, "%s/no/where.pdf", dir);
    buf_putc(&path, 0);
    print_save(t->print, path.p);
    finish();
    CHECK(t->print != NULL);
    eval("document.querySelector('.trouble').textContent", "The file could not be saved there.");
    path.n = 0;
    buf_printf(&path, "%s/a.pdf", dir);
    buf_putc(&path, 0);
    print_save(t->print, path.p);
    finish();
    CHECK(!t->print);
    CHECK(file_read(path.p, &pdf) && str_starts(buf_str(&pdf), S("%PDF-")));
    CHECK_STR(str_c(app.wins.p[0]->toast.text), S("Saved a.pdf"));
    Buf name = {0};
    win_file_name(S("A/B: long"), ".pdf", &name);
    CHECK_STR(str_c(name.p), S("A-B- long.pdf"));
    buf_free(&name);
    buf_free(&path);
    buf_free(&pdf);
}

/**
 * Test a long file: it is written a little at a time, says how far it is, can be stopped, and the
 * window does not wait for it.
 * @param dir (const char*)
 * @return (void)
 */
static void long_file(const char* dir) {
    Tab* t      = show(S("<!DOCTYPE html><title>Long</title><style>p{margin:0;height:400px}"
                         "</style><p></p><script>for(let i=0;i<4000;i++)"
                         "document.write('<p>'+i+' the quick brown fox')</script>"));
    Printing* q = preview();
    Buf path = {0}, pdf = {0};
    buf_printf(&path, "%s/long.pdf", dir);
    buf_putc(&path, 0);
    const int n = q->nwanted;
    CHECK(n > 100);
    print_save(q, path.p);
    CHECK(q->writing);
    const f64 from = cpu_ms();
    print_step(t, 4);
    const f64 took = cpu_ms() - from;
    CHECK(t->print == q && q->writing);
    if (t->print != q || !q->writing)
        return;
    CHECK(q->left > 0 && q->left < n && took < 500);
    eval("document.querySelector('.go').disabled+' '+"
         "document.querySelector('.fields').hasAttribute('inert')+' '+"
         "/^[0-9]+ of [0-9]+ pages$/.test(document.querySelector('.count').textContent)",
         "true true true");
    print_wish(q, PRINT_CANCEL);
    print_step(t, 4);
    CHECK(t->print == q && !q->writing);
    eval("document.querySelector('.go').disabled+' '+"
         "document.querySelector('.fields').hasAttribute('inert')",
         "false false");
    CHECK(access(path.p, F_OK) != 0);
    print_save(q, path.p);
    finish();
    CHECK(!t->print && file_read(path.p, &pdf) && str_starts(buf_str(&pdf), S("%PDF-")));
    preview();
    print_save(t->print, path.p);
    print_step(t, 4);
    act("document.querySelector('button').click()");
    CHECK(t->print && !t->print->writing);
    act("document.querySelector('button').click()");
    CHECK(!t->print);
    buf_free(&path);
    buf_free(&pdf);
}

/**
 * Test sending to a printer, which may refuse.
 * @return (void)
 */
static void sends(void) {
    Tab* t      = show(S(LONG));
    Printing* q = preview();
    eval("[...document.querySelector('select').options].map(o=>o.text).join()",
         "Save as PDF,Office,Home");
    act(FIND "f('Printer').selectedIndex=2;tell(f('Printer'));f('Copies').value='3';"
             "f('Pages').value='1';tell(f('Copies'))");
    CHECK(q->place == 2 && q->copies == 3);
    eval("document.querySelector('.go').textContent", "Print");
    refuse = true;
    act("document.querySelector('.go').click()");
    finish();
    CHECK(t->print == q);
    eval("document.querySelector('.trouble').textContent", "The printer did not take the pages.");
    refuse = false;
    act("document.querySelector('.go').click()");
    finish();
    CHECK(!t->print && sent.copies == 3 && !sent.two_sided && !sent.landscape);
    CHECK(fabsf(sent.w - 595) < 1 && fabsf(sent.h - 842) < 1);
    CHECK_STR(str_c(sent_to), S("two"));
    CHECK_STR(str_c(sent_title), S("A/B: long"));
    CHECK(str_starts(buf_str(&sent_pdf), S("%PDF-")) && access(sent_file, F_OK) != 0);
    CHECK(preview()->place == 2);
    act(FIND "f('Printer').selectedIndex=0;tell(f('Printer'))");
    CHECK(!t->print->place && !app.prof.set.print.on_paper);
}

/**
 * Test printing a PDF file: a sheet for each page that lies as the page does, the file itself when
 * all of it is saved, and pictures of the pages that are wanted for paper.
 * @param dir (const char*)
 * @return (void)
 */
static void files(const char* dir) {
    Maker m  = {0};
    Buf path = {0}, url = {0}, out = {0};
    put_obj(&m, 1, "<</Type/Catalog/Pages 2 0 R>>");
    put_obj(&m, 2, "<</Type/Pages/Count 2/Kids[3 0 R 4 0 R]>>");
    put_obj(&m, 3, "<</Type/Page/Parent 2 0 R/MediaBox[0 0 595 842]/Contents 5 0 R>>");
    put_obj(&m, 4, "<</Type/Page/Parent 2 0 R/MediaBox[0 0 800 400]/Contents 5 0 R>>");
    put_stream(&m, 5, "", S("0 0 1 rg 100 100 200 200 re f"));
    put_end(&m, "");
    buf_printf(&path, "%s/book.pdf", dir);
    buf_putc(&path, 0);
    CHECK(file_write(path.p, buf_str(&m.b)));
    Tab* t = front();
    print_close(t);
    buf_printf(&url, "file://%s", path.p);
    win_navigate(app.wins.p[0], buf_str(&url));
    for (int i = 0; i < 500 && !page_pdf(t->page, NULL); i++)
        rest(2);
    rest(10);
    Printing* q = preview();
    CHECK(q && q->sheets.n == 2);
    if (!q || q->sheets.n != 2)
        return;
    CHECK(q->sheets.p[0].h > q->sheets.p[0].w && q->sheets.p[1].w > q->sheets.p[1].h);
    rest(20);
    const Surface* pic = q->sheets.p[0].pic;
    CHECK(pic != NULL);
    if (pic) {
        const f32 k  = (f32)pic->w / 595;
        const u32 in = pic->px[(int)((842 - 200) * k) * pic->stride + (int)(200 * k)];
        CHECK((in & 0xffffff) == 0x0000ff && (pic->px[0] & 0xffffff) == 0xffffff);
    }
    eval("[...document.querySelectorAll('.row')].filter(e=>e.getClientRects().length)"
         ".map(e=>e.firstChild.textContent).join()",
         "Printer,Pages,Paper");
    path.n = 0;
    buf_printf(&path, "%s/copy.pdf", dir);
    buf_putc(&path, 0);
    print_save(q, path.p);
    finish();
    CHECK(!t->print);
    CHECK(file_read(path.p, &out) && str_eq(buf_str(&out), buf_str(&m.b)));
    preview();
    act(FIND "f('Printer').selectedIndex=2;tell(f('Printer'));f('Pages').value='2';"
             "tell(f('Pages'))");
    act("document.querySelector('.go').click()");
    finish();
    CHECK(!t->print);
    PdfStatus st;
    Buf made = {0};
    buf_puts(&made, buf_str(&sent_pdf));
    PdfFile* d = pdf_open(&made, &st);
    f32 w = 0, h = 0;
    CHECK(d && st == PDF_OK && pdf_page_count(d) == 1);
    if (d)
        pdf_page_size(d, 0, &w, &h);
    CHECK(fabsf(w - 842) < 1 && fabsf(h - 595) < 1);
    pdf_close(d);
    buf_free(&m.b);
    buf_free(&path);
    buf_free(&url);
    buf_free(&out);
}

/**
 * Test printing from a private window: no title reaches the system, and settings are shared.
 * @return (void)
 */
static void privately(void) {
    KEEP_APP;
    const PrintWish was = app.prof.set.print;
    Tab* home           = show(S(LONG));
    Page* below         = home->page;
    preview();
    CHECK(private_window(S("about:blank")) && app_private());
    app_enter(app_private());
    Tab* t = show(S(LONG));
    preview();
    CHECK(t->print && !home->print && home->page == below && app_now == app_private());
    act(FIND "f('Printer').selectedIndex=1;tell(f('Printer'));f('Paper').selectedIndex=3;"
             "tell(f('Paper'))");
    CHECK(app_home()->prof.set.print.on_paper && app_home()->prof.set.print.paper == 4);
    act("document.querySelector('.go').click()");
    CHECK(!t->print);
    CHECK_STR(str_c(sent_title), S("Page"));
    preview();
    win_command(app.wins.p[0], CMD_CLOSE_WINDOW);
    for (int i = 0; i < 50 && app_private(); i++)
        apps_pump(1);
    CHECK(!app_private() && app_now == app_home() && !home->print);
    app.prof.set.print = was;
}

/**
 * Test the ways out: other commands, another address, the reader below, and closing the tab.
 * @return (void)
 */
static void ends(void) {
    Tab* t    = show(S(LONG));
    Page* web = t->page;
    preview();
    win_command(app.wins.p[0], CMD_FIND);
    CHECK(!t->print && t->page == web && app.wins.p[0]->focus == FOCUS_FIND);
    find_close(app.wins.p[0]);
    preview();
    CHECK(!tab_may_sleep(t));
    inches = true;
    CHECK(str_eq(str_c(print_paper()->name), S("A4")));
    app.prof.set.print.paper = 0;
    CHECK(str_eq(str_c(print_paper()->name), S("US Letter")));
    inches = false;
    win_navigate(app.wins.p[0], S("about:blank"));
    rest(3);
    CHECK(!t->print);
    show(S("<!DOCTYPE html><title>x</title><p>y<script>addEventListener('afterprint',"
           "()=>document.title='told')</script>"));
    preview();
    win_open(app.wins.p[0], S(""), true, -1);
    rest(2);
    CHECK(t->print && front() != t);
    win_select(app.wins.p[0], tabs_find(app.wins.p[0], t));
    rest(2);
    print_close(t);
    rest(3);
    CHECK_STR(str_c(t->title), S("told"));
    preview();
    tab_drop_page(t);
    CHECK(!t->page && !t->print);
    set_z(&t->url, S("about:blank"));
    tab_ensure(t);
    rest(3);
    preview();
    win_open(app.wins.p[0], S(""), true, -1);
    win_close_tab(app.wins.p[0], tabs_find(app.wins.p[0], t));
    rest(3);
    CHECK(front() && !front()->print);
}

/**
 * Print a page that closes its tab when it is told of that, and one that does so when it is over.
 * @param dir (const char*) for the pages, as one may close itself only if it is the first of a tab
 * @return (void)
 */
static void leaves(const char* dir) {
    static const char* const when[] = {"beforeprint", "afterprint"};
    for (size_t i = 0; i < ARRAY_LEN(when); i++) {
        Win* w         = app.wins.p[0];
        const size_t n = w->tabs.n;
        Buf html = {0}, url = {0};
        buf_printf(&url, "file://%s/%s.html", dir, when[i]);
        buf_putc(&url, 0);
        buf_printf(&html, "<!DOCTYPE html><p>x<script>addEventListener('%s',()=>close())</script>",
                   when[i]);
        CHECK(file_write(url.p + 7, buf_str(&html)));
        Tab* t = win_open(w, str_c(url.p), true, -1);
        for (int k = 0; k < 200 && t->loading; k++)
            rest(1);
        CHECK(front() == t && w->tabs.n == n + 1);
        win_command(w, CMD_PRINT);
        CHECK((t->print != NULL) == (i == 1));
        print_close(t);
        CHECK(!t->win && !t->print && w->tabs.n == n && win_tab(w));
        rest(3);
        buf_free(&html);
        buf_free(&url);
    }
}

/**
 * Be the app: run what comes in on stdin until it ends the process.
 * @param profile (const char*)
 * @return (int)
 */
static int be_app(const char* profile) {
    drive_file = "-";
    setenv("DRIVE_HIDDEN", "1", 1);
    print_set_ops(&made_up);
    return shell_main(profile, NULL, 0, 0);
}

/**
 * Run lines in the app and return what it prints.
 * @param self (char*) this program
 * @param profile (char*)
 * @param lines (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void drive(char* self, char* profile, Str lines, Buf* out) {
    extern char** environ;
    int to[2], from[2], status = -1;
    pid_t pid = 0;
    posix_spawn_file_actions_t files;
    posix_spawnattr_t attr;
    CHECK(pipe(to) == 0 && pipe(from) == 0);
    fcntl(to[1], F_SETFD, FD_CLOEXEC);
    fcntl(from[0], F_SETFD, FD_CLOEXEC);
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, to[0], 0);
    posix_spawn_file_actions_adddup2(&files, from[1], 1);
    posix_spawn_file_actions_adddup2(&files, 2, 2);
    CHECK(posix_spawn(&pid, self, &files, &attr, (char*[]){self, profile, NULL}, environ) == 0);
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&files);
    close(to[0]);
    close(from[1]);
    CHECK(write(to[1], lines.p, lines.n) == (ssize_t)lines.n);
    close(to[1]);
    char in[512];
    for (;;) {
        struct pollfd f = {.fd = from[0], .events = POLLIN};
        const ssize_t n = poll(&f, 1, 60000) > 0 ? read(from[0], in, sizeof in) : -1;
        if (n < 0)
            kill(pid, SIGKILL);
        if (n <= 0)
            break;
        buf_put(out, in, (size_t)n);
    }
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    close(from[0]);
}

/**
 * Test window.print() from a click: the script waits, nothing else of the page runs, a Return that
 * was on its way does not print, and a command that closes the tab is carried out after it.
 * @param self (char*)
 * @param dir (const char*)
 * @return (void)
 */
static void waits(char* self, const char* dir) {
    static const char html[] =
        "<!DOCTYPE html><title>new</title><button onclick='go()'>Print</button><script>let log=[];"
        "for(const e of ['beforeprint','afterprint'])addEventListener(e,()=>log.push(e));"
        "function go(){setTimeout(()=>{log.push('timer');document.title=log.join()},50);"
        "log.push('call');print();log.push('back')}</script>";
    Buf lines = {0}, out = {0}, path = {0}, profile = {0};
    buf_printf(&path, "%s/w.html", dir);
    buf_putc(&path, 0);
    buf_printf(&profile, "%s/app", dir);
    buf_putc(&profile, 0);
    FILE* f = fopen(path.p, "w");
    CHECK(f && fputs(html, f) >= 0 && !fclose(f));
    buf_printf(&lines,
               "size 1000 700\nopen about:blank\nnav file://%s\nwait 800\nat button\nclick @\nkey "
               "36 cr\nwait 1500\necho A\n"
               "state\nkey 53 esc\nwait 600\necho B\nstate\nat button\nclick @\nwait 1000\n"
               "key 17 t cmd\nkey 13 w cmd\nwait 800\necho C\nstate\nquit\n",
               path.p);
    drive(self, profile.p, buf_str(&lines), &out);
    const Str s       = buf_str(&out);
    const ptrdiff_t a = str_find(s, S("A\n")), b = str_find(s, S("\nB\n")),
                    c = str_find(s, S("\nC\n"));
    CHECK(a >= 0 && b > a && c > b);
    if (a >= 0 && b > a && c > b) {
        CHECK(str_find(str_sub(s, (size_t)a, (size_t)b), S("title=\"new\"")) >= 0);
        CHECK(str_find(str_sub(s, (size_t)a, (size_t)b), S("ask ")) < 0);
        CHECK(str_find(str_sub(s, (size_t)b, (size_t)c),
                       S("title=\"call,beforeprint,afterprint,back,timer\"")) >= 0);
        CHECK(str_find(str_sub(s, (size_t)c, s.n), S("w.html")) < 0);
    }
    buf_free(&lines);
    buf_free(&out);
    buf_free(&path);
    buf_free(&profile);
}

/**
 * Test printing from a window.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc > 1)
        return be_app(argv[1]);
    char dir[] = "/tmp/cbprintXXXXXX", prof[40];
    if (!mkdtemp(dir))
        return 1;
    signal(SIGPIPE, SIG_IGN);
    snprintf(prof, sizeof prof, "%s/p", dir);
    print_set_ops(&made_up);
    bool busy;
    CHECK(app_init(prof, false, &busy));
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 1);
    rest(3);
    ranges();
    wishes();
    choices();
    saves(dir);
    long_file(dir);
    sends();
    files(dir);
    privately();
    ends();
    leaves(dir);
    waits(argv[0], dir);
    buf_free(&sent_pdf);
    app_free();
    CHECK(file_remove_all(dir));
    TEST_DONE();
}
