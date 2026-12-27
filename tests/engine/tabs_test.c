#include "engine.h"
#include "os.h"
#include <stdio.h>
#ifdef __APPLE__
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif
#if __has_feature(address_sanitizer)
#include <sanitizer/allocator_interface.h>
#endif

#define ROUNDS 50
#define WARM 10

static const char page_html[] =
    "<!DOCTYPE html><title>t</title><style>p{color:red}p:first-letter{color:blue}</style>"
    "<body><iframe srcdoc='<p>inner'></iframe><script>"
    "const keep=[];"
    "for(let i=0;i<3000;i++){const p=document.createElement('P');p.textContent='row '+i;"
    "p.addEventListener('click',()=>keep.push(i));document.body.append(p);"
    "keep.push(p.tagName+i,{i,p});}"
    "setInterval(()=>keep.length,1e6);"
    "try{throw 'plain'}catch(e){}"
    "const el=document.createElement(document.body.lastChild.tagName);"
    "if(el.tagName!=='P')document.title='bad';"
    "setTimeout(()=>{throw 'uncaught'},0);"
    "</script>";

#define NATIVE_COUNTS 1
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#undef NATIVE_COUNTS
#define NATIVE_COUNTS 0
#endif
#endif

typedef struct Use {
    size_t js, native;
} Use;

/**
 * Return the bytes that malloc has given out and not got back.
 * @return (size_t)
 */
static size_t malloc_used(void) {
#if __has_feature(address_sanitizer)
    return __sanitizer_get_current_allocated_bytes();
#elif defined(__APPLE__)
    malloc_statistics_t s;
    malloc_zone_statistics(NULL, &s);
    return s.size_in_use;
#elif defined(__GLIBC__)
    struct mallinfo2 s = mallinfo2();
    return s.uordblks + s.hblkhd;
#elif defined(_WIN32)
    size_t used   = 0;
    _HEAPINFO one = {0};
    while (_heapwalk(&one) == _HEAPOK)
        used += one._useflag == _USEDENTRY ? one._size : 0;
    return used;
#else
    return (size_t)os_mem_used();
#endif
}

/**
 * Open the page, run it until it is idle, close it and measure what is left.
 * @param b (Browser*)
 * @return (Use)
 */
static Use one_tab(Browser* b) {
    Page* p = page_new(b, NULL, 800, 600, 1);
    page_load_html(p, str_c(page_html), S("http://tabs.test/"));
    page_run(p, 5000);
    page_update_rendering(p);
    if (!str_eq(page_title(p), S("t")))
        panic("tabs_test: the page did not work: " STR_FMT, STR_ARG(page_title(p)));
    page_free(p);
    js_gc(browser_runtime(b));
    return (Use){js_heap_used(browser_runtime(b)), malloc_used()};
}

/**
 * Leave a page that holds 100 MB and has been at rest for another one, and see that the memory is
 * free soon, though nothing asks for more.
 * @param b (Browser*)
 * @param next (const char*) the other page
 * @return (bool)
 */
static bool left_behind(Browser* b, const char* next) {
    JSRuntime* rt = browser_runtime(b);
    Page* p       = page_new(b, NULL, 800, 600, 1);
    page_load_html(p,
                   S("<script>onunload = () => {}; const all = []; for (let i = 0; i < 25; i++) "
                     "all.push(new Uint8Array(4e6))</script>"),
                   S("http://tabs.test/"));
    page_run(p, 5000);
    js_gc(rt);
    bool held = js_heap_used(rt) > 90000000;
    page_load_html(p, str_c(next), S("http://tabs.test/next"));
    f64 end = now_ms() + 10000;
    while (js_heap_used(rt) > 50000000 && now_ms() < end) {
        page_step(p, 10);
        os_sleep(1);
    }
    bool ok = held && js_heap_used(rt) < 50000000;
    if (!ok)
        printf("FAILED: %zu MB of a page outlast it: %s\n", js_heap_used(rt) >> 20, next);
    page_free(p);
    return ok;
}

/**
 * Run the rounds; the later ones may not need more than the first ones did.
 * @return (int)
 */
int main(void) {
    Browser* b = browser_new(NULL);
    Use early = {0}, late = {0};
    for (int i = 0; i < ROUNDS; i++) {
        late = one_tab(b);
        if (i == WARM)
            early = late;
    }
    bool left = left_behind(b, "<p>at rest");
    left &= left_behind(b, "<p id=p><script>let n = 0; (function f() { requestAnimationFrame(f); "
                           "p.textContent = n++ })()</script>");
    browser_free(b);
    printf("tabs: after %d tabs js %zu KB, malloc %zu KB; after %d js %zu KB, malloc %zu KB\n",
           WARM + 1, early.js >> 10, early.native >> 10, ROUNDS, late.js >> 10, late.native >> 10);
    bool ok = late.js <= early.js + (64 << 10) &&
              (!NATIVE_COUNTS || late.native < early.native + (1 << 20));
    printf("%s\n", ok ? "ok" : "FAILED: closed tabs keep memory");
    return !ok || !left;
}
