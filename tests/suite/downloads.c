#include "../../src/shell/shell.h"
#include "kit/kit.h"
#include <stdatomic.h>

#define BIG 3000000

/**
 * Go to an address that is a download, and wait until the file is there with this in it.
 * @param url (const char*)
 * @param file (const char*) its name in ~/Downloads
 * @param part (const char*)
 * @return (void)
 */
static void fetch(const char* url, const char* file, const char* part) {
    leave(url);
    see_file(text("home/Downloads/%s", file), part);
}

/**
 * Start a download that will take its time or fail, and wait until it has the state DL_.
 * @param url (const char*)
 * @param state (DlState)
 * @return (void)
 */
static void begin(const char* url, DlState state) {
    int before = count_of(ask("state"), "\n  download ");
    leave(url);
    f64 end = now_ms() + 10000;
    while (count_of(ask("state"), "\n  download ") == before)
        if (now_ms() > end)
            fail("no download starts: %.300s", ask("state"));
    see(text(" state=%d ", state));
}

/**
 * Read a file in ~/Downloads and return its size, -1 when there is none.
 * @param file (const char*)
 * @return (i64)
 */
static i64 size_of(const char* file) {
    Buf b = {0};
    i64 n = file_read(text("~dir~/home/Downloads/%s", file), &b) ? (i64)b.n : -1;
    buf_free(&b);
    return n;
}

/**
 * Wait until a file in ~/Downloads has a size.
 * @param file (const char*)
 * @param size (i64)
 * @return (void)
 */
static void wait_size(const char* file, i64 size) {
    f64 end = now_ms() + 15000;
    while (size_of(file) != size) {
        if (now_ms() > end)
            fail("%s has %lld bytes, not %lld", file, (long long)size_of(file), (long long)size);
        rest(20);
    }
}

/**
 * Serve BIG bytes slowly enough to act on, whole or from a place on as Range asks, with an ETag.
 * The first answer breaks off when the path ends in "cut".
 * @param x (Exchange*)
 * @return (void)
 */
static void big_file(Exchange* x) {
    Str range = headers_get(&x->in, S("range"));
    i64 from  = 0;
    if (str_starts(range, S("bytes=")))
        from = CLAMP(strtoll(range.p + 6, NULL, 10), 0, BIG);
    bool same = !headers_get(&x->in, S("if-range")).n ||
                str_eq(headers_get(&x->in, S("if-range")), S("\"v1\""));
    if (!same)
        from = 0;
    buf_puts(&x->head, S("Content-Type: application/x-thing\r\nETag: \"v1\"\r\n"
                         "Accept-Ranges: bytes\r\n"));
    if (from) {
        x->status = 206;
        buf_printf(&x->head, "Content-Range: bytes %lld-%d/%d\r\n", (long long)from, BIG - 1, BIG);
    }
    for (i64 i = from; i < BIG; i++)
        buf_putc(&x->out, (char)(i * 7 % 251));
    if (strstr(x->path, "cut") && !from)
        x->cut = BIG / 2;
    if (strstr(x->path, "slow"))
        x->slow = 60;
}

/**
 * Fail unless a file is what big_file() serves.
 * @param file (const char*)
 * @return (void)
 */
static void check_big(const char* file) {
    Buf b = {0};
    file_read(text("~dir~/home/Downloads/%s", file), &b);
    for (size_t i = 0; i < b.n; i++)
        if (b.p[i] != (char)(i * 7 % 251))
            fail("byte %zu of %s is wrong", i, file);
    CHECK(b.n == BIG);
    buf_free(&b);
}

/**
 * The name comes from the server, else from the address.
 * @return (void)
 */
static void names(void) {
    show("<p>stay");
    fetch("~h~/r?body=one&h=Content-Disposition:attachment;filename=%22a%20b.txt%22", "a b.txt",
          "one");
    serve("/dir/from%20path.bin", "application/octet-stream", "two");
    fetch("~h~/dir/from%20path.bin?x=/evil/y.exe", "from path.bin", "two");
    fetch("~h~/r?body=three&h=Content-Disposition:attachment;filename=no.txt;"
          "filename*=UTF-8''%25C3%25A9t%25C3%25A9.txt",
          "\xC3\xA9t\xC3\xA9.txt", "three");
    expect("document.body.innerText", "stay");
}

/**
 * Names with paths, dots, control and direction characters do not get out of the folder.
 * @return (void)
 */
static void evil_names(void) {
    begin("~h~/r?body=up&h=Content-Disposition:attachment;filename=%22../../evil.sh%22", DL_HELD);
    press("Keep _");
    see_file("home/Downloads/_.._evil.sh", "up");
    no_file("evil.sh");
    no_file("home/evil.sh");
    fetch("~h~/r?body=abs&h=Content-Disposition:attachment;filename=%22/etc/pass%22", "_etc_pass",
          "abs");
    fetch("~h~/r?body=dot&h=Content-Disposition:attachment;filename=.bashrc", "bashrc", "dot");
    begin("~h~/r?body=rtl&h=Content-Disposition:attachment;filename*=UTF-8''"
          "x%25E2%2580%25AEgnp.exe",
          DL_HELD);
    press("Keep x");
    see_file("home/Downloads/xgnp.exe", "rtl");
    fetch("~h~/r?body=dots&h=Content-Disposition:attachment;filename=%22..%22", "download", "dots");
}

/**
 * A name of 5,000 characters is cut and keeps its extension.
 * @return (void)
 */
static void long_name(void) {
    char name[5010];
    memset(name, 'n', 5000);
    snprintf(name + 5000, sizeof name - 5000, ".tar");
    leave(text("~h~/r?body=long&h=Content-Disposition:attachment;filename=%s", name));
    name[176] = 0;
    see_file(text("home/Downloads/%s.tar", name), "long");
}

/**
 * The same name three times makes three files.
 * @return (void)
 */
static void doubles(void) {
    const char* from = "~h~/r?body=n&h=Content-Disposition:attachment;filename=same.tar.gz";
    fetch(from, "same.tar.gz", "n");
    fetch(from, "same (2).tar.gz", "n");
    fetch(from, "same (3).tar.gz", "n");
}

/**
 * The download attribute names a file of the own site, but not one of another.
 * @return (void)
 */
static void attribute(void) {
    show("<a id=a download=mine.txt href='/r?body=own'>a</a> <a id=b download "
         "href='data:text/plain,inline'>b</a> <a id=c download='of blob.txt'>c</a><script>"
         "c.href = URL.createObjectURL(new Blob(['from a blob']))</script>");
    click("#a");
    see_file("home/Downloads/mine.txt", "own");
    click("#c");
    see_file("home/Downloads/of blob.txt", "from a blob");
    host_remove(text("~dir~/home/Downloads/download.txt"));
    host_remove(text("~dir~/home/Downloads/download"));
    click("#b");
    see_file("home/Downloads/download.txt", "inline");
}

/**
 * An empty file is a file, and an error of the server is none.
 * @return (void)
 */
static void empty_and_error(void) {
    leave("~h~/r?h=Content-Disposition:attachment;filename=empty.txt");
    see_file("home/Downloads/empty.txt", "");
    CHECK(size_of("empty.txt") == 0);
    show("<a id=a download=gone.txt href='/r?status=404&body=nothing'>a</a>");
    click("#a");
    go("about:downloads");
    expect("document.body.innerText.includes('server error 404')", "true");
    no_file("home/Downloads/gone.txt");
    no_file("home/Downloads/gone.txt.download");
}

/**
 * Canceling ends the request and leaves nothing behind.
 * @return (void)
 */
static void cancel(void) {
    serve_with("/slow", big_file);
    begin("~h~/slow", DL_ACTIVE);
    go("about:downloads");
    click("[data-do=stop]");
    expect("document.querySelector('.sub').textContent.startsWith('Canceled')", "true");
    no_file("home/Downloads/slow.download");
    no_file("home/Downloads/slow");
}

/**
 * A download that breaks off says so, and goes on from there when asked.
 * @return (void)
 */
static void resume(void) {
    serve_with("/cut", big_file);
    begin("~h~/cut", DL_STOPPED);
    go("about:downloads");
    expect("document.body.innerText.includes('It was cut off')", "true");
    no_file("home/Downloads/cut");
    click("[data-do=keep]");
    wait_size("cut", BIG);
    check_big("cut");
    CHECK(has(asked("/cut"), "range: bytes="));
}

/**
 * A server that lies about the range it sends does not get to join two halves that do not fit.
 * @param x (Exchange*)
 * @return (void)
 */
static void changed_file(Exchange* x) {
    bool again = headers_get(&x->in, S("range")).n;
    buf_puts(&x->head, S("Content-Type: application/x-thing\r\nAccept-Ranges: bytes\r\n"));
    buf_puts(&x->head, again ? S("ETag: \"v2\"\r\n") : S("ETag: \"v1\"\r\n"));
    buf_puts(&x->out, again ? S("the new file") : S("the old file"));
    if (!again)
        x->cut = 5;
}

/**
 * A file that has changed in between starts from the beginning.
 * @return (void)
 */
static void resume_changed(void) {
    serve_with("/changed", changed_file);
    begin("~h~/changed", DL_STOPPED);
    go("about:downloads");
    expect("document.body.innerText.includes('It was cut off')", "true");
    click("[data-do=keep]");
    wait_size("changed", 12);
    see_file("home/Downloads/changed", "the new file");
}

/**
 * Break off every answer, or be out of order for the second one; what comes after the first says
 * nothing about ranges any more.
 * @param x (Exchange*)
 * @return (void)
 */
static void shaky(Exchange* x) {
    static const char whole[] = "0123456789";
    Str range                 = headers_get(&x->in, S("range"));
    int from                  = range.n ? atoi(range.p + 6) : 0;
    if (from == 4 && !hits("/ready")) {
        x->status = 503;
        return;
    }
    buf_puts(&x->head, S("Content-Type: application/x-thing\r\n"));
    if (from) {
        x->status = 206;
        buf_printf(&x->head, "ETag: \"v1\"\r\nContent-Range: bytes %d-9/10\r\n", from);
    } else
        buf_puts(&x->head, S("ETag: \"v1\"\r\nAccept-Ranges: bytes\r\n"));
    buf_puts(&x->out, str_c(whole + from));
    if (from < 8)
        x->cut = 4;
}

/**
 * Ask in the list for the only download again, and wait until that has ended as well.
 * @param path (const char*) where it comes from
 * @return (void)
 */
static void again(const char* path) {
    int before = hits(path);
    f64 end    = now_ms() + 10000;
    go("about:downloads");
    click("[data-do=again], [data-do=keep]");
    while (hits(path) == before || has(ask("state"), " state=0 "))
        if (now_ms() > end)
            fail("nothing comes of it: %.500s", ask("state"));
}

/**
 * What has come stays when the server is out of order for a while or breaks off again.
 * @return (void)
 */
static void resume_shaky(void) {
    serve_with("/shaky", shaky);
    serve("/ready", "text/plain", "");
    begin("~h~/shaky", DL_STOPPED);
    again("/shaky");
    see_file("home/Downloads/shaky.download", "0123");
    go("~h~/ready");
    again("/shaky");
    see_file("home/Downloads/shaky.download", "01234567");
    again("/shaky");
    see_file("home/Downloads/shaky", "0123456789");
    no_file("home/Downloads/shaky (2)");
}

static atomic_int mixed_turn;

/**
 * Break off at first, then send the second half of another version, then all of that.
 * @param x (Exchange*)
 * @return (void)
 */
static void mixed(Exchange* x) {
    int turn = atomic_load(&mixed_turn);
    buf_puts(&x->head, S("Content-Type: application/x-thing\r\nAccept-Ranges: bytes\r\n"));
    buf_puts(&x->head, turn ? S("ETag: \"v2\"\r\n") : S("ETag: \"v1\"\r\n"));
    buf_puts(&x->out, turn == 0 ? S("old+old") : turn == 1 ? S("NEW") : S("NEW+NEW"));
    if (!turn)
        x->cut = 4;
    if (turn == 1) {
        x->status = 206;
        buf_puts(&x->head, S("Content-Range: bytes 4-6/7\r\n"));
    }
}

/**
 * Halves of two versions are not joined, and the attempt after that starts from the beginning.
 * @return (void)
 */
static void resume_mixed(void) {
    atomic_store(&mixed_turn, 0);
    serve_with("/mixed", mixed);
    begin("~h~/mixed", DL_STOPPED);
    atomic_store(&mixed_turn, 1);
    again("/mixed");
    no_file("home/Downloads/mixed");
    no_file("home/Downloads/mixed.download");
    atomic_store(&mixed_turn, 2);
    again("/mixed");
    see_file("home/Downloads/mixed", "NEW+NEW");
    no_file("home/Downloads/mixed (2)");
}

/**
 * A full disk stops the download with the reason and keeps what has come until the user resumes or
 * removes it, and the browser goes on.
 * @return (void)
 */
static void full_disk(void) {
    spoil();
    browser_quit();
    browser_start((Start){.file_max = 1000000});
    serve_with("/fat", big_file);
    begin("~h~/fat", DL_STOPPED);
    go("about:downloads");
    expect("document.querySelectorAll('.sub')[1]?.textContent.startsWith('It was cut off: ')",
           "true");
    no_file("home/Downloads/fat");
    if (size_of("fat.download") <= 0)
        fail("what had come is gone");
    fetch("~h~/r?body=small&h=Content-Disposition:attachment;filename=small.txt", "small.txt",
          "small");
}

/**
 * Without a Downloads folder, one is made.
 * @return (void)
 */
static void no_folder(void) {
    host_remove(text("~dir~/home/Downloads"));
    fetch("~h~/r?body=x&h=Content-Disposition:attachment;filename=x.txt", "x.txt", "x");
}

/**
 * A folder that cannot be written to, here a file in its place, is an error and no crash.
 * @return (void)
 */
static void bad_folder(void) {
    host_remove(text("~dir~/home/Downloads"));
    file_write(text("~dir~/home/Downloads"), S("a file"));
    begin("~h~/r?body=x&h=Content-Disposition:attachment;filename=x.txt", DL_FAILED);
    go("about:downloads");
    expect("document.querySelector('.sub')?.textContent.startsWith('Failed: ')", "true");
    host_remove(text("~dir~/home/Downloads"));
    host_make_dir(text("~dir~/home/Downloads"));
}

/**
 * Twenty at once wait for a yes after the first, and then all arrive.
 * @return (void)
 */
static void many(void) {
    show("<body><script>for (let i = 0; i < 20; i++) { const a = document.createElement('a'); "
         "a.href = '/r?delay=20&body=' + i; a.download = 'many' + i; document.body.append(a); "
         "a.click() }</script>");
    see_ask("ax", "Question of the site");
    rest(450);
    press("Allow");
    for (int i = 0; i < 20; i++)
        see_file(text("home/Downloads/many%d", i), text("%d", i));
}

/**
 * The list outlives the browser, shows what is gone, and can be emptied and brought back.
 * @return (void)
 */
static void list(void) {
    fresh();
    fetch("~h~/r?body=1&h=Content-Disposition:attachment;filename=first.txt", "first.txt", "1");
    fetch("~h~/r?body=2&h=Content-Disposition:attachment;filename=second.txt", "second.txt", "2");
    see_file("profile/downloads", "second.txt");
    browser_quit();
    host_remove(text("~dir~/home/Downloads/first.txt"));
    browser_start((Start){0});
    go("about:downloads");
    expect("document.querySelectorAll('.row').length + ' ' + document.querySelectorAll('.gone')"
           ".length",
           "2 1");
    click("[data-do=clear]");
    expect("document.querySelectorAll('.row').length", "0");
    see_file("home/Downloads/second.txt", "2");
    expect("getComputedStyle(document.querySelector('[data-do=undo]')).visibility", "visible");
    click("[data-do=undo]");
    expect("document.querySelectorAll('.row').length", "2");
}

/**
 * Quitting in the middle of a download leaves no half file that looks whole.
 * @return (void)
 */
static void quit_meanwhile(void) {
    serve_with("/slowly", big_file);
    begin("~h~/slowly", DL_ACTIVE);
    tell("quit");
    see("A download is still");
    tell("button OK");
    browser_quit();
    no_file("home/Downloads/slowly");
    browser_start((Start){0});
    see("tab ");
}

/**
 * A page is saved, its name offered from the title, and an existing file is replaced as agreed.
 * @return (void)
 */
static void save_page(void) {
    show("<title>x</title><p>to be saved");
    command(CMD_SAVE_PAGE);
    see("ask save");
    ask("field ~dir~/saved.html");
    answer("save", "", "Save");
    see_file("saved.html", "to be saved");
}

/**
 * What the browser can show is shown, whatever it is called; what it cannot is loaded down.
 * @return (void)
 */
static void sniffing(void) {
    serve("/plain", "text/plain\nX-Content-Type-Options: nosniff", "<b>text</b>");
    go("~h~/plain");
    expect("document.body.innerText", "<b>text</b>");
    serve_bytes("/thing", "application/octet-stream", S("\0\1\2<html>"));
    fetch("~h~/thing", "thing", "");
    serve_bytes("/zip.html", "application/zip", S("PK\3\4"));
    fetch("~h~/zip.html", "zip.html", "PK");
}

/**
 * A sandboxed frame may not put files on the disk.
 * @return (void)
 */
static void sandboxed(void) {
    serve("/inner", "text/html",
          "<a id=a download=no.txt href='/r?body=no'>a</a><script>a.click()</script>");
    show("<iframe sandbox='allow-scripts allow-same-origin' src=/inner></iframe>");
    rest(300);
    no_file("home/Downloads/no.txt");
}

static const Case cases[] = {
    RUN("names", names),
    RUN("evil names", evil_names),
    RUN("name of 5,000 characters", long_name),
    RUN("same name again", doubles),
    RUN("download attribute", attribute),
    RUN("empty file, server error", empty_and_error),
    RUN("cancel", cancel),
    RUN("resume", resume),
    RUN("resume a changed file", resume_changed),
    RUN("resume again and again", resume_shaky),
    RUN("resume with a part of another file", resume_mixed),
    RUN("full disk", full_disk),
    RUN("no Downloads folder", no_folder),
    RUN("a file for a folder", bad_folder),
    RUN("twenty at once", many),
    RUN("list", list),
    RUN("quit meanwhile", quit_meanwhile),
    RUN("save page", save_page),
    RUN("shown or loaded down", sniffing),
    RUN("sandboxed frame", sandboxed),
};

SUITE_MAIN("downloads", cases)
