#include "web_test.h"

/**
 * Interrupt hook that stops the script when it is asked for the third time.
 * @param ud (void*) an int*, how often it was
 * @return (bool)
 */
static bool third_time(void* ud) { return ++*(int*)ud >= 3; }

/**
 * Check that a pattern that matches for ages can be stopped as a loop can.
 * @return (void)
 */
static void test_stop(void) {
    int asked   = 0;
    Page* p     = wt_page("<body>");
    const f64 t = now_ms();
    js_set_interrupt(p->rt, third_time, &asked);
    wt_eval(p, "var after = 0; new URLPattern({pathname: '/((?:a|aa)+)b'}).test({pathname: '/' + "
               "'a'.repeat(60)}); after = 1");
    js_set_interrupt(p->rt, NULL, NULL);
    CHECK(asked == 3 && now_ms() - t < 5000);
    wt_eval(p, "eq(after, 0, 'nothing runs behind it'); eq(new URLPattern({pathname: "
               "'/((?:a|aa)+)b'}).test({pathname: '/aab'}), true, 'and all is well again')");
    wt_free(p);
}

/**
 * Test script order, timers, rejections and modules.
 * @return (int)
 */
int main(void) {
    test_stop();
    wt_run("order",
           "<body><script>const log = []; setTimeout(() => { log.push('timer'); eq(log.join(), "
           "'sync,micro,then,sync2,timer', 'order'); let t = performance.now(), n = 0;\n"
           " const id = setInterval(() => { if (++n === 3) { clearInterval(id); "
           "ok(performance.now() - t >= 10, 'interval'); requestAnimationFrame(ts => { ok(ts > 0, "
           "'frame'); requestIdleCallback(d => { ok(d.timeRemaining() >= 0, 'idle'); done(); }); "
           "}); } }, 5); });\n"
           "queueMicrotask(() => log.push('micro')); Promise.resolve().then(() => "
           "log.push('then')); log.push('sync');</script><script>log.push('sync2');</script>");
    wt_run(
        "rejections",
        "<body><script>let n = 0; window.addEventListener('unhandledrejection', e => { "
        "eq(e.reason, 5, 'reason'); n++; e.preventDefault(); setTimeout(() => e.promise.catch(() "
        "=> {})); });\n"
        "window.addEventListener('rejectionhandled', () => { eq(n, 1, 'only the unhandled one'); "
        "done(); }); Promise.reject(5); const p = Promise.reject(6); p.catch(() => {});</script>");
    wt_run("modules",
           "<body><script type=importmap>{\"imports\": {\"lib\": \"data:text/javascript,export let "
           "v = 1; export const add = () => ++v; export default import.meta.url.slice(0, 5)\", "
           "\"j\": \"data:application/json,{%22a%22:[1]}\"}}</script>\n"
           "<script type=module>import d, {v, add} from 'lib'; import * as ns from 'lib'; import j "
           "from 'j' with {type: 'json'}; import t from 'data:text/html,hi' with {type: 'text'};\n"
           "add(); eq(v, 2, 'live binding'); eq(ns.v, 2, 'namespace'); eq(d, 'data:', "
           "'import.meta.url'); eq(j.a[0], 1, 'json'); eq(t, 'hi', 'text'); eq(this, undefined, "
           "'this');\n"
           "const again = await import('lib'); ok(again === ns, 'one instance'); await "
           "import('nope').then(() => ok(false, 'bare'), e => ok(e instanceof TypeError, 'bare "
           "specifier'));\n"
           "await import('data:text/javascript,)').catch(e => ok(e instanceof SyntaxError, 'syntax "
           "error')); await import('data:text/plain,1').catch(e => ok(e instanceof TypeError, "
           "'wrong type'));\n"
           "await import('data:x/y,1', {with: {type: ''}}).catch(e => ok(e instanceof TypeError, "
           "'an empty type')); done();</script>");
    wt_run("error before load",
           "<body><script>const log = []; onerror = m => { log.push(m); return true; "
           "};</script><script type=module src='data:text/javascript,throw 7' "
           "onload='log.push(1)'></script><script type=module src='data:text/javascript,)' "
           "onload='log.push(2)'></script>\n"
           "<script type=module src='data:text/plain,1' onerror='log.push(3)'></script><script "
           "type=module>eq(log.join(), \"Uncaught 7,1,Uncaught SyntaxError: Unexpected token "
           "')',2,3\", 'errors are reported before load'); done();</script>");
    wt_run("current script",
           "<body><script id=s>eq(document.currentScript, s, 'currentScript'); const e = "
           "document.createElement('script'); e.text = \"eq(document.currentScript, e, 'nested'); "
           "window.ran = 1\"; document.body.append(e); eq(window.ran, 1, 'inserted inline scripts "
           "run at once');\n"
           "eq(document.currentScript, s, 'restored'); const c = e.cloneNode(true); window.ran = "
           "0; document.body.append(c); eq(window.ran, 0, 'the clone of a started script does not "
           "run'); document.body.innerHTML = '<script>ran = 9<\\/script>'; eq(ran, 0, 'nor does "
           "innerHTML'); done();</script>");
    wt_run(
        "write",
        "<body><script>document.write('<p id=w>a<script>window.got = w.textContent<\\/script>b'); "
        "eq(got, 'awindow.got = w.textContent', 'write runs scripts in place'); eq(w.textContent, "
        "'awindow.got = w.textContentb', 'parsed at once');</script><script>done()</script>");
    TEST_DONE();
}
