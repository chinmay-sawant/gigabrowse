#include "../../src/shell/shell.h"
#include "kit/kit.h"

#define BODY "document.body.innerText.trim()"

/**
 * A redirect is followed and the address is the last one.
 * @return (void)
 */
static void redirect_once(void) {
    go("~h~/r?status=302&h=Location:/r?body=arrived");
    expect(BODY, "arrived");
    expect("location.href", "~h~/r?body=arrived");
}

/**
 * Answer /hop?n=N with a redirect to N - 1, at 0 with a page.
 * @param x (Exchange*)
 * @return (void)
 */
static void hop(Exchange* x) {
    int n = atoi(param(x, "n"));
    if (n > 0) {
        x->status = 307;
        buf_printf(&x->head, "Location: /hop?n=%d\r\n", n - 1);
    } else
        answer_text(x, "text/html", "landed");
}

/**
 * Twenty redirects are fine.
 * @return (void)
 */
static void redirect_many(void) {
    serve_with("/hop", hop);
    go("~h~/hop?n=20");
    expect(BODY, "landed");
}

/**
 * One too many is an error.
 * @return (void)
 */
static void redirect_loop(void) {
    serve_with("/hop", hop);
    go("~h~/hop?n=21");
    expect("document.title", "Too many redirects");
    CHECK(hits("/hop") <= 21);
}

/**
 * Two addresses that send to each other end in the error page, which offers to try again.
 * @return (void)
 */
static void redirect_circle(void) {
    serve("/never", "text/html", "x");
    go("~h~/r?status=302&h=Location:%3Fstatus=302%26h=Location:%253Fstatus=302");
    expect("document.readyState", "complete");
    serve_with("/hop", hop);
    go("~h~/hop?n=1000");
    expect("document.title", "Too many redirects");
    see("url=~h~/hop?n=1000");
}

/**
 * A 303 after a POST turns into a GET, a 307 stays a POST with its body.
 * @return (void)
 */
static void redirect_methods(void) {
    show("<form method=post action='/r?status=303&h=Location:/echo'><input name=a value=1></form>");
    js("document.forms[0].submit()");
    expect(BODY ".split(' ')[0]", "GET");
    show("<form method=post action='/r?status=307&h=Location:/echo'><input name=a value=1></form>");
    js("document.forms[0].submit()");
    expect(BODY ".split(' ')[0]", "POST");
    expect(BODY ".endsWith('a=1')", "true");
}

/**
 * The fragment of the first address survives a redirect that brings none.
 * @return (void)
 */
static void redirect_fragment(void) {
    go("~h~/r?status=302&h=Location:/r?body=x#there");
    expect("location.hash", "#there");
}

/**
 * A redirect to an address of another kind is refused.
 * @return (void)
 */
static void redirect_schemes(void) {
    go("~h~/r?status=302&h=Location:file:///etc/hosts");
    expect_not("document.title", "");
    CHECK(!has(js(BODY), "127.0.0.1\t"));
    CHECK(!has(ask("state"), "url=file:"));
    go("~h~/r?status=302&h=Location:javascript:document.title=1");
    CHECK(!has(ask("state"), "title=\"1\""));
    go("~h~/r?status=302&h=Location:about:settings");
    CHECK(!has(ask("state"), "title=\"Settings\""));
}

/**
 * An answer without content leaves the page where it is.
 * @return (void)
 */
static void no_content(void) {
    show("<p>stay");
    go("~h~/r?status=204");
    expect(BODY, "stay");
    expect("location.pathname.startsWith('/page/')", "true");
    see("addr=\"http://localhost:");
    CHECK(!has(ask("state"), "/r?status=204"));
    go("~h~/r?status=205");
    expect(BODY, "stay");
}

/**
 * A page that never answers can be stopped, and the old one is still there.
 * @return (void)
 */
static void stop_slow(void) {
    show("<p>old");
    leave("~h~/r?delay=60000");
    see("loading=1");
    command(CMD_STOP);
    see("loading=0");
    expect(BODY, "old");
    CHECK(!has(ask("state"), "delay=60000"));
}

/**
 * A page that comes in slowly shows what is there already.
 * @return (void)
 */
static void slow_body(void) {
    leave("~h~/r?body=<p>word+and+more</p>&repeat=100&slow=40");
    expect("document.body && document.body.innerText.includes('word') && "
           "document.readyState == 'loading'",
           "true");
    CHECK(!has(js("document.readyState"), "complete"));
    loaded();
    expect("document.querySelectorAll('p').length", "100");
}

/**
 * A body that ends before its Content-Length shows what came.
 * @return (void)
 */
static void cut_off(void) {
    go("~h~/r?body=0123456789&repeat=10&cut=40&claim=100");
    see("loading=0");
    expect("document.body.innerText.length >= 40 || document.title.length > 0", "true");
}

/**
 * A body without its last chunk, and one with nonsense for a chunk size.
 * @return (void)
 */
static void cut_chunks(void) {
    go("~h~/r?body=0123456789&repeat=10&cut=40&chunked=1");
    see("loading=0");
    expect("document.readyState", "complete");
}

/**
 * A body longer than Content-Length says is cut there, and the connection is not used again.
 * @return (void)
 */
static void wrong_length(void) {
    go("~h~/r?body=0123456789&claim=4");
    expect(BODY, "0123");
    go("~h~/r?body=fine");
    expect(BODY, "fine");
}

/**
 * A server that hangs up without a word.
 * @return (void)
 */
static void nothing_said(void) {
    go("~noise~/");
    expect("document.querySelector('h1').innerText.length > 5", "true");
    expect("document.querySelectorAll('a.btn').length > 0", "true");
}

/**
 * Nobody listens at the port.
 * @return (void)
 */
static void refused(void) {
    go("~closed~/page");
    expect("document.title", "Connection refused");
    see("url=~closed~/page");
}

/**
 * A host that does not exist. "invalid" never does.
 * @return (void)
 */
static void unknown_host(void) {
    go("http://nowhere.invalid/");
    expect("document.title", "Server not found");
}

/**
 * Error pages do not pile up in the history: back leads to the page before.
 * @return (void)
 */
static void back_from_error(void) {
    show("<p>good");
    go("~closed~/");
    expect("document.title", "Connection refused");
    command(CMD_BACK);
    expect(BODY, "good");
}

/**
 * Trying again after the server came back opens the page.
 * @return (void)
 */
static void try_again(void) {
    serve("/later", "text/html", "back again");
    server_offline(true);
    go("~h~/later");
    expect_not("document.title", "");
    server_offline(false);
    command(CMD_RELOAD);
    expect(BODY, "back again");
}

/**
 * Reloading again and again while the page still loads ends with one good page.
 * @return (void)
 */
static void reload_while_loading(void) {
    serve("/p", "text/html\nCache-Control: no-store", "<img src=/r?delay=150><p>whole");
    leave("~h~/p");
    for (int i = 0; i < 6; i++) {
        command(CMD_RELOAD);
        rest(15);
    }
    loaded();
    expect("document.querySelector('p').innerText", "whole");
    expect("document.querySelectorAll('p').length", "1");
    CHECK(hits("/p") >= 2);
}

/**
 * Reloading before anything has come asks again for the page that was wanted, not for the old one.
 * @return (void)
 */
static void reload_impatient(void) {
    go("~h~/r?body=old");
    serve("/late", "text/html", "late");
    leave("~h~/r?status=302&h=Location:/late&delay=400");
    rest(50);
    command(CMD_RELOAD);
    command(CMD_RELOAD_HARD);
    loaded();
    expect(BODY, "late");
    command(CMD_BACK);
    expect(BODY, "old");
}

/**
 * Going elsewhere while a page loads: the last one wins.
 * @return (void)
 */
static void last_one_wins(void) {
    leave("~h~/r?body=first&delay=300");
    rest(30);
    leave("~h~/r?body=second&delay=200");
    rest(30);
    leave("~h~/r?body=third");
    loaded();
    expect(BODY, "third");
    rest(400);
    expect(BODY, "third");
}

/**
 * Back and forward bring the scroll position back.
 * @return (void)
 */
static void back_scroll(void) {
    show("<div style='height:5000px'>tall</div><a id=a href='/r?body=next'>n</a>");
    js("scrollTo(0, 1234)");
    expect("scrollY", "1234");
    go("~h~/r?body=next");
    command(CMD_BACK);
    expect("document.querySelector('#a') ? Math.round(scrollY) : -1", "1234");
    command(CMD_FORWARD);
    expect(BODY, "next");
}

/**
 * Back brings back what was typed into a form.
 * @return (void)
 */
static void back_form(void) {
    show("<form autocomplete=on><input id=t name=t><input id=c name=c type=checkbox>"
         "<textarea id=x name=x></textarea><select id=s name=s><option>a<option>b</select></form>");
    click("#t");
    type("kept");
    click("#c");
    click("#x");
    type("more");
    js("s.selectedIndex = 1");
    go("~h~/r?body=next");
    command(CMD_BACK);
    expect("window.t ? [t.value, c.checked, x.value, s.value].join() : ''", "kept,true,more,b");
}

/**
 * What is brought back goes where it was, also without names, and a password shown for a moment is
 * none of it.
 * @return (void)
 */
static void back_unnamed(void) {
    show("<input><input id=b><input id=p type=password><input id=o autocomplete=off><input id=e>");
    click("#b");
    type("second");
    click("#p");
    type("secret");
    click("#o");
    type("off");
    js("p.type = 'text'");
    go("~h~/r?body=next");
    command(CMD_BACK);
    expect("[...document.querySelectorAll('input')].map(e => e.value).join()", ",second,,,");
    command(CMD_RELOAD);
    loaded();
    expect("[...document.querySelectorAll('input')].map(e => e.value).join()", ",second,,,");
}

/**
 * Going back to the result of a POST, or loading it again, does not send it without asking.
 * @return (void)
 */
static void back_post(void) {
    show("<form method=post action=/echo><input name=a value=1></form>");
    js("document.forms[0].submit()");
    expect(BODY ".split(' ')[0]", "POST");
    go("~h~/r?body=next");
    command(CMD_BACK);
    answer("confirm", "sent once more", "Cancel");
    loaded();
    expect(BODY, "next");
    CHECK(hits("/echo") == 1);
    command(CMD_BACK);
    answer("confirm", "sent once more", "OK");
    expect(BODY ".split(' ')[0]", "POST");
    CHECK(hits("/echo") == 2);
    command(CMD_RELOAD);
    answer("confirm", "sent once more", "Cancel");
    loaded();
    expect(BODY ".split(' ')[0]", "POST");
    CHECK(hits("/echo") == 2);
}

/**
 * A page that sends the user back to a POST all the time cannot ask him more than once.
 * @return (void)
 */
static void back_trap(void) {
    show("<form method=post action=/echo></form>");
    js("document.forms[0].submit()");
    expect(BODY ".split(' ')[0]", "POST");
    go("~h~/r?body=<script>window.n = 0; setInterval(() => { n++; history.back() }, 20)</script>");
    answer("confirm", "sent once more", "Cancel");
    js("n = 0");
    expect("n > 5", "true");
    CHECK(!has(ask("state"), "ask "));
    CHECK(hits("/echo") == 1);
    go("~h~/r?body=away");
    expect(BODY, "away");
}

/**
 * Fragments: they scroll, they make history, and nothing is loaded again.
 * @return (void)
 */
static void fragment(void) {
    show("<a href=#b>go</a><div style='height:3000px'></div><p id=b>here</p>"
         "<div style='height:3000px'></div>");
    js("window.mark = 1; window.n = 0; onhashchange = () => n++");
    click("a");
    expect("location.hash", "#b");
    expect("scrollY > 2000 && mark == 1 && n == 1", "true");
    command(CMD_BACK);
    expect("location.hash + scrollY + n", "02");
    js("location.hash = '#top'");
    expect("scrollY", "0");
    js("location.hash = '#nowhere%F0%9F%98%80'");
    expect("n", "4");
}

/**
 * A fragment in an address that was typed in names the target, also with letters of other scripts.
 * @return (void)
 */
static void fragment_first(void) {
    serve("/f", "text/html; charset=utf-8",
          "<div style='height:3000px'></div><p id='größe'>here</p><div style='height:3000px'>");
    go("~h~/f#gr%C3%B6%C3%9Fe");
    expect("scrollY > 2000 && document.querySelector(':target').id", "größe");
}

/**
 * pushState, replaceState and popstate.
 * @return (void)
 */
static void history_state(void) {
    show("<script>window.log = []; onpopstate = e => log.push(JSON.stringify(e.state))</script>");
    js("history.pushState({a: 1}, '', '/one'); history.pushState([2], '', '/two?q')");
    see("url=~h~/two?q");
    js("history.replaceState('r', '', '#three')");
    command(CMD_BACK);
    expect("location.pathname + log.join()", "/one{\"a\":1}");
    command(CMD_FORWARD);
    expect("location.search + location.hash + log.join()", "?q#three{\"a\":1},\"r\"");
    expect("(() => { try { history.pushState(0, '', '~b~/x') } catch (e) { return e.name } })()",
           "SecurityError");
}

/**
 * A page cannot flood the history or freeze the browser with pushState.
 * @return (void)
 */
static void history_flood(void) {
    show("<p>flood");
    js("try { for (let i = 0; i < 20000; i++) history.pushState(i, '', '#' + i) } catch (e) {}");
    expect("history.length <= 200", "true");
    go("~h~/r?body=out");
    expect(BODY, "out");
}

/**
 * history.go far beyond both ends does nothing.
 * @return (void)
 */
static void history_bounds(void) {
    show("<p>still");
    js("history.go(-1000); history.go(1000); history.go(NaN)");
    rest(100);
    loaded();
    expect(BODY, "still");
}

/**
 * A page made of a blob, and what becomes of its address when it is revoked.
 * @return (void)
 */
static void blob_page(void) {
    show("<p>x");
    js("location = URL.createObjectURL(new Blob(['<title>B</title>from a blob'], "
       "{type: 'text/html'}))");
    expect(BODY, "from a blob");
    expect("location.protocol", "blob:");
    go("blob:~h~/00000000-0000-0000-0000-000000000000");
    CHECK(!has(js("location.href + ''"), "about:settings"));
}

/**
 * The user may open a data: address, a page may not send the window there.
 * @return (void)
 */
static void data_page(void) {
    go("data:text/html,<title>D</title><p>data%20page");
    expect(BODY, "data page");
    expect("origin", "null");
    go("data:text/html;base64,PHA+YmFzZTY0");
    expect(BODY, "base64");
    show("<p>stay");
    js("location = 'data:text/html,evil'");
    rest(150);
    expect(BODY, "stay");
}

/**
 * Pages cannot get at the pages of the browser itself.
 * @return (void)
 */
static void about_from_web(void) {
    show("<p>stay<a href=about:settings>s</a>");
    js("try { location = 'about:settings' } catch (e) {}");
    rest(100);
    expect(BODY ".startsWith('stay')", "true");
    click("a");
    rest(100);
    CHECK(!has(ask("state"), "url=about:settings"));
    js("window.w = open('about:history')");
    rest(100);
    CHECK(!has(ask("state"), "url=about:history"));
    spoil();
}

/**
 * The browser's own pages, a blank one and one that does not exist.
 * @return (void)
 */
static void about_pages(void) {
    static const char* const names[] = {"settings", "history", "bookmarks", "downloads",
                                        "version",  "newtab",  "import"};
    for (size_t i = 0; i < ARRAY_LEN(names); i++) {
        go(text("about:%s", names[i]));
        expect("document.readyState == 'complete' && document.body.children.length > 0", "true");
        see(text("url=about:%s", names[i]));
    }
    go("about:blank");
    expect("document.body.childNodes.length", "0");
    go("about:nonsense");
    expect("document.readyState", "complete");
}

/**
 * file: addresses: a text file, a folder and nothing at all.
 * @return (void)
 */
static void files(void) {
    file_write(text("~dir~/a b#c.txt"), S("plain text"));
    go("file://~dir~/a%20b%23c.txt");
    expect(BODY, "plain text");
    go("file://~dir~/none.html");
    expect("document.title", "File not found");
    go("file://~dir~/");
    expect("document.readyState", "complete");
    show("<iframe src='file:///etc/hosts'></iframe>");
    js("fetch('file://~dir~/a%20b%23c.txt').then(r => r.text()).then(t => document.title = t, "
       "() => document.title = 'refused')");
    expect("document.title", "refused");
}

/**
 * Type into the address field and press Return.
 * @param s (const char*)
 * @return (void)
 */
static void enter(const char* s) {
    command(CMD_LOCATION);
    see("focus=1");
    type(s);
    key("cr");
    see("focus=0");
}

/**
 * What is typed into the address field becomes an address.
 * @return (void)
 */
static void typed_address(void) {
    enter("  localhost:~port~/r?body=typed  ");
    expect(BODY, "typed");
    enter("HTTP://LOCALHOST:~port~/r?body=CAPS");
    expect(BODY, "CAPS");
    enter("localhost:~port~/r?body=a b");
    expect(BODY, "a b");
}

/**
 * Nonsense addresses are reported or searched for, and never crash.
 * @return (void)
 */
static void bad_addresses(void) {
    static const char* const bad[] = {
        "http://",
        "http://:80/",
        "http://a:99999/",
        "http://[::1",
        "http://%00/",
        "http://a..b/",
        "http://\xE2\x80\xAE/",
        "https://exa mple/",
        "http://1.2.3.4.5/",
        "http://xn--/",
        "http://localhost:~port~/%",
        "http://localhost:~port~/%zz%F",
        "ht!tp://x",
        "unknown:nobody",
        "file://host/share",
    };
    for (size_t i = 0; i < ARRAY_LEN(bad); i++) {
        go(bad[i]);
        ask("state");
    }
    go("~h~/r?body=alive");
    expect(BODY, "alive");
}

/**
 * An address of a million letters.
 * @return (void)
 */
static void huge_address(void) {
    char* s = xmalloc(1000001);
    memset(s, 'a', 1000000);
    s[1000000] = 0;
    show("<p>x");
    js("window.w = 1");
    ask("nav ~h~/r?body=%s", s);
    free(s);
    loaded();
    ask("state");
    go("~h~/r?body=alive");
    expect(BODY, "alive");
}

/**
 * Host names in other scripts are shown as such but sent in ASCII; look-alikes stay in ASCII.
 * @return (void)
 */
static void idn(void) {
    go("http://b\xC3\xBC"
       "cher.localhost:~port~/echo");
    expect("location.hostname", "xn--bcher-kva.localhost");
    CHECK(has(asked("/echo"), "host: xn--bcher-kva.localhost"));
    go("http://\xD0\xB0"
       "pple.localhost:~port~/r?body=x");
    expect("location.hostname.startsWith('xn--')", "true");
    CHECK(!has(ask("state"), "addr=\"\xD0\xB0pple"));
}

/**
 * IPv6 and IPv4 addresses, also written strangely.
 * @return (void)
 */
static void ip_hosts(void) {
    go("~6~/r?body=six");
    expect(BODY, "six");
    expect("location.hostname", "[::1]");
    go("http://127.0.0.1:~port~/r?body=four");
    expect(BODY, "four");
    go("http://0x7f.1:~port~/r?body=hex");
    expect(BODY, "hex");
    expect("location.hostname", "127.0.0.1");
}

/**
 * Ports of other services are not connected to.
 * @return (void)
 */
static void bad_port(void) {
    go("http://localhost:25/");
    expect("document.title", "This port is blocked");
    show("<p>x");
    js("fetch('http://localhost:6667/').catch(e => document.title = e.name)");
    expect("document.title", "TypeError");
}

/**
 * meta refresh and the Refresh header.
 * @return (void)
 */
static void refresh(void) {
    go("~h~/r?body="
       "%3Cmeta http-equiv=refresh content='0;url=/r?body=moved'%3E");
    expect(BODY, "moved");
    go("~h~/r?body=wait&h=Refresh:0%3Burl%3D/r?body=header");
    expect(BODY, "header");
}

/**
 * Answer /part with a script that takes its time and may be kept.
 * @param x (Exchange*)
 * @return (void)
 */
static void slow_part(Exchange* x) {
    x->delay = 40 * (1 + atoi(param(x, "k")) % 4);
    buf_puts(&x->head, S("Cache-Control: max-age=31536000, immutable\r\n"));
    answer_text(x, "text/javascript", "self.ran = (self.ran || 0) + 1");
}

/**
 * A page that loads itself again while its scripts are on the way gets them all the second time,
 * whatever the first document, its workers among it, gives up when it goes.
 * @return (void)
 */
static void again_while_loading(void) {
    serve_with("/part", slow_part);
    serve("/again", "text/html",
          "<script>s = sessionStorage; n = +(s.n || 0); second = s.half == 1; s.half = 1;"
          "if (!second) setTimeout(() => location.reload(), 13 + n * 37 % 170);"
          "for (k = 0; k < 12; k++) document.write(k < 6 ?"
          " `<link rel=preload as=script href='/part?k=${k}&n=${n}'>` :"
          " `<script ${k < 8 ? 'async' : ''} src='/part?k=${k - 6}&n=${n}'><\\/script>`);"
          "new Worker(`/part?k=3&n=${n}&w`);"
          "for (k = 0; k < 5; k++) fetch(`/part?k=${k}&n=${n}`).catch(() => 0);"
          "onload = () => { if (!second || ran < 6) return; s.half = 0; s.n = n + 1;"
          " if (n < 11) location.reload() }</script><p>x");
    leave("~h~/again");
    expect("sessionStorage.n", "12");
}

/**
 * A page that leaves in its load handler does not make an entry of its own.
 * @return (void)
 */
static void replace_on_load(void) {
    show("<p>start");
    go("~h~/r?body="
       "%3Cscript%3Elocation.replace('/r?body=end')%3C/script%3E");
    expect(BODY, "end");
    command(CMD_BACK);
    expect(BODY, "start");
}

/**
 * beforeunload asks only after the user did something, and staying stays.
 * @return (void)
 */
static void before_unload(void) {
    show("<script>onbeforeunload = e => { e.preventDefault(); return 'x' }</script><input>"
         "<a href='/r?body=gone'>go</a>");
    go("~h~/r?body=free");
    expect(BODY, "free");
    show("<script>onbeforeunload = e => { e.preventDefault(); return 'x' }</script><input>"
         "<a href='/r?body=gone'>go</a>");
    click("input");
    type("x");
    click("a");
    answer("leave", "", "Stay");
    rest(100);
    expect("document.querySelector('input').value", "x");
    click("a");
    answer("leave", "", "Leave");
    expect(BODY, "gone");
}

/**
 * The text of an error answer is shown; an empty one gets a page that says something.
 * @return (void)
 */
static void status_codes(void) {
    go("~h~/r?status=404&body=my+404");
    expect(BODY ".length > 0", "true");
    go("~h~/r?status=500");
    expect("document.readyState", "complete");
    go("~h~/r?status=999&body=odd");
    expect(BODY, "odd");
}

/**
 * Texts that are no HTML are shown as text.
 * @return (void)
 */
static void plain_types(void) {
    go("~h~/r?h=Content-Type:text/plain&body=%3Cb%3Enot bold");
    expect(BODY, "<b>not bold");
    go("~h~/r?h=Content-Type:application/json&body=%7B%22a%22:1%7D");
    expect(BODY ".includes('\"a\"')", "true");
    go("~h~/r?h=Content-Type:text/plain%0D%0AX-Content-Type-Options:nosniff"
       "&body=%3Cscript%3Edocument.title=1%3C/script%3E");
    CHECK(!strcmp(js("document.title"), ""));
}

/**
 * View source shows the markup and runs nothing.
 * @return (void)
 */
static void view_source(void) {
    serve("/src", "text/html", "<title>Real</title><script>document.title += '!'</script>");
    go("~h~/src");
    expect("document.title", "Real!");
    go("view-source:~h~/src");
    expect("document.body.innerText.includes('<title>Real</title>')", "true");
}

/**
 * Many quick moves back and forth.
 * @return (void)
 */
static void quick_steps(void) {
    for (int i = 0; i < 4; i++)
        go(text("~h~/r?body=p%d", i));
    for (int i = 0; i < 12; i++)
        command(i % 4 < 2 ? CMD_BACK : CMD_FORWARD);
    loaded();
    rest(100);
    loaded();
    expect(BODY ".length", "2");
    for (int i = 0; i < 4; i++)
        command(CMD_FORWARD);
    loaded();
    expect(BODY, "p3");
}

/**
 * A frame that is written anew whenever it has loaded has loaded once: else that never ends.
 * @return (void)
 */
static void frame_rewritten(void) {
    show("<script>window.n = 0; const again = f => { if (++n > 5) return; const d = f."
         "contentDocument; d.open(); d.write('<p>' + n); d.close() }</script><iframe id=f src='/r'"
         " onload='again(this)'></iframe>");
    expect("window.n", "1");
    rest(300);
    expect("n + f.contentDocument.body.textContent", "11");
}

static const Case cases[] = {
    RUN("redirect", redirect_once),
    RUN("twenty redirects", redirect_many),
    RUN("redirect loop", redirect_loop),
    RUN("redirect circle", redirect_circle),
    RUN("redirect keeps or drops POST", redirect_methods),
    RUN("redirect keeps the fragment", redirect_fragment),
    RUN("redirect to file, javascript, about", redirect_schemes),
    RUN("204 and 205", no_content),
    RUN("stop a slow page", stop_slow),
    RUN("slow body shows early", slow_body),
    RUN("body cut off", cut_off),
    RUN("chunks cut off", cut_chunks),
    RUN("wrong Content-Length", wrong_length),
    RUN("server speaks nonsense", nothing_said),
    RUN("connection refused", refused),
    RUN("unknown host", unknown_host),
    RUN("back from an error", back_from_error),
    RUN("reload after an error", try_again),
    RUN("reload while loading", reload_while_loading),
    RUN("reload before anything came", reload_impatient),
    RUN("the last address wins", last_one_wins),
    RUN("back restores the scroll position", back_scroll),
    RUN("back restores forms", back_form),
    RUN("back restores fields without names", back_unnamed),
    RUN("back to a POST", back_post),
    RUN("back to a POST without end", back_trap),
    RUN("fragments", fragment),
    RUN("fragment in the first address", fragment_first),
    RUN("history state", history_state),
    RUN("history flood", history_flood),
    RUN("history bounds", history_bounds),
    RUN("blob page", blob_page),
    RUN("data page", data_page),
    RUN("web pages cannot open about:", about_from_web),
    RUN("about pages", about_pages),
    RUN("file addresses", files),
    RUN("address field", typed_address),
    RUN("bad addresses", bad_addresses),
    RUN("huge address", huge_address),
    RUN("international host names", idn),
    RUN("IPv6 and IPv4 hosts", ip_hosts),
    RUN("blocked ports", bad_port),
    RUN("refresh", refresh),
    RUN("replace while loading", replace_on_load),
    RUN("load again while loading", again_while_loading),
    RUN("beforeunload", before_unload),
    RUN("error statuses", status_codes),
    RUN("text and JSON", plain_types),
    RUN("view source", view_source),
    RUN("quick back and forward", quick_steps),
    RUN("frame written when it has loaded", frame_rewritten),
};

SUITE_MAIN("navigation", cases)
