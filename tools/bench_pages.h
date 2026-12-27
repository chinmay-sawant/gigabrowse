#ifndef BENCH_PAGES_H
#define BENCH_PAGES_H
#include "image.h"
#include <stdio.h>

#define BENCH_IMAGES 60
#define BENCH_ROWS 5000

typedef struct BenchPage {
    char path[24];
    const char* type;
    Buf body;
} BenchPage;

typedef VEC(BenchPage) BenchPages;

typedef struct BenchKernel {
    const char *name, *code;
} BenchKernel;

static const char* const bench_loads[][2] = {{"/small", "small page"},
                                             {"/article", "long article"},
                                             {"/table", "5,000 table rows"},
                                             {"/heavy", "heavy CSS"},
                                             {"/images", "60 images"}};

static const char bench_tell[] =
    "<script>const tell=(what,more)=>fetch('/at?p='+what+'&'+location.search.slice(1)+more);"
    "const after=f=>{const c=new MessageChannel;c.port1.onmessage=f;c.port2.postMessage(0)};"
    "addEventListener('load',()=>requestAnimationFrame(()=>{"
    "after(()=>tell('laid','&h='+document.documentElement.scrollHeight+'&w='+innerWidth+'&v='+"
    "innerHeight+'&d='+devicePixelRatio+'&i='+[...document.images].filter(i=>i.naturalWidth)"
    ".length));"
    "const mark=document.createElement('p');mark.textContent='.';"
    "mark.setAttribute('elementtiming','end');"
    "mark.setAttribute('style','position:absolute;top:0;left:0;margin:0');"
    "document.body.append(mark);let at=0;"
    "if(PerformanceObserver.supportedEntryTypes.includes('element'))"
    "new PerformanceObserver(l=>{for(const e of l.getEntries()){at=Math.max(at,e.renderTime);"
    "if(e.identifier=='end')setTimeout(()=>tell('painted','&late='+(performance.now()-at)),100)}})"
    ".observe({type:'element',buffered:true});"
    "else requestAnimationFrame(()=>after(()=>tell('painted','')))}))</script>";

static const BenchKernel bench_kernels[] = {
    {"recursion", "const fib=n=>n<2?n:fib(n-1)+fib(n-2);return fib(25)"},
    {"loops", "let a=0,x=0.5;for(let i=0;i<1000;i++)for(let "
              "j=0;j<500;j++){a=(a+i*j)&65535;x+=(a%7)*.25}return a+x"},
    {"objects",
     "class V{constructor(x,y){this.x=x;this.y=y}add(o){return new V(this.x+o.x,this.y+o.y)}}"
     "let s=new V(0,0);const all=[];for(let i=0;i<50000;i++){const v=new V(i,i&7);all.push(v);"
     "s=s.add(v)}for(const v of all)v.x+=v.y;return s.x+s.y+all[777].x"},
    {"strings",
     "let s='';for(let i=0;i<20000;i++)s+='item '+i+', ';let h=0;for(let i=0;i<s.length;i++)"
     "h=(h*31+s.charCodeAt(i))|0;const p=s.split(', ');return h+p.map(x=>x.toUpperCase().slice(2))"
     ".join('-').length+s.indexOf('item 19999')+s.replaceAll('item','thing').length"},
    {"arrays",
     "let r=42;const a=[];for(let i=0;i<20000;i++){r=(r*1103515245+12345)%2147483648;a.push(r)}"
     "const b=a.map(x=>x%1000).filter(x=>x&1);a.sort((x,y)=>x-y);return a[100]+b.reduce((x,y)=>"
     "x+y,0)+[...new Set(b)].length+a.slice(5,500).reverse().indexOf(a[50])"},
    {"closures", "const make=n=>{let c=n;return{up:()=>++c,get:()=>c}};let t=0;for(let i=0;i<30000;"
                 "i++){const m=make(i);m.up();m.up();t+=m.get()}const twice=f=>x=>f(f(x));let g=x=>"
                 "x+1;for(let i=0;i<12;i++)g=twice(g);return t+g(0)"},
    {"JSON",
     "const a=[];for(let i=0;i<3000;i++)a.push({id:i,name:'user '+i,tags:['a','b\\n',String(i)],"
     "at:{x:i/3,y:null,on:i%2==0}});const t=JSON.stringify(a);const b=JSON.parse(t);"
     "return t.length+b[2999].at.x+b.length"},
    {"regular expressions",
     "let t='';for(let i=0;i<2000;i++)t+='On 2024-0'+(i%9+1)+'-1'+i%10+' user'+i+'@mail'+i%7+"
     "'.example wrote \"line '+i+'\"; ';let n=0;for(const m of t.matchAll(/(\\d{4})-(\\d\\d)-"
     "(\\d\\d)/g))n+=+m[2];n+=t.match(/[\\w.]+@[\\w.]+\\b/g).length;return n+t.replace("
     "/\"([^\"]*)\"/g,(m,x)=>x.length).length+t.split(/;\\s*/).length"},
    {"typed arrays",
     "const N=200000,s=new Uint8Array(N);let c=0;for(let i=2;i<N;i++){if(s[i])continue;c++;"
     "for(let j=i*2;j<N;j+=i)s[j]=1}const n=40,a=new Float64Array(n*n).fill(1.5),b=a.map((v,i)=>"
     "v+i),r=new Float64Array(n*n);for(let i=0;i<n;i++)for(let j=0;j<n;j++){let t=0;for(let k=0;"
     "k<n;k++)t+=a[i*n+k]*b[k*n+j];r[i*n+j]=t}return c+r[77]"},
    {"DOM operations",
     "const box=document.createElement('div');document.body.append(box);for(let i=0;i<1000;i++){"
     "const d=document.createElement('p');d.className='c'+i%5;d.textContent='row '+i;"
     "d.setAttribute('data-i',i);box.append(d)}let n=box.querySelectorAll('p.c3').length;"
     "for(const e of box.querySelectorAll('[data-i$=\"7\"]')){e.classList.add('on');n+="
     "e.parentNode.children.length}n+=box.children[500].offsetTop>0?1:0;box.innerHTML='<b>x</b>'"
     ".repeat(500);n+=box.childNodes.length;box.remove();return n"},
};

/**
 * Return the next number of a repeatable random sequence.
 * @param state (u32*)
 * @return (u32)
 */
static u32 bench_random(u32* state) {
    *state = *state * 1664525u + 1013904223u;
    return *state >> 8;
}

/**
 * Append a sentence of made-up text.
 * @param out (Buf*)
 * @param state (u32*)
 * @param words (int)
 * @return (void)
 */
static void bench_sentence(Buf* out, u32* state, int words) {
    static const char* const bank[] = {
        "river", "stone",  "the",    "under", "window", "carried", "of",      "a",
        "light", "slowly", "and",    "paper", "city",   "between", "morning", "with",
        "every", "small",  "engine", "in",    "quiet",  "letters", "because", "measured",
        "to",    "from",   "bridge", "was",   "over",   "garden",  "that",    "remembered"};
    for (int i = 0; i < words; i++)
        buf_printf(out, "%s%s", i ? " " : "", bank[bench_random(state) % ARRAY_LEN(bank)]);
    buf_puts(out, S(". "));
}

/**
 * Add a page with the common head; the caller appends the rest of its body.
 * @param pages (BenchPages*)
 * @param path (const char*)
 * @param head (const char*) more for the head
 * @return (Buf*) valid until the next page is added
 */
static Buf* bench_page(BenchPages* pages, const char* path, const char* head) {
    BenchPage page = {.type = "text/html; charset=utf-8"};
    snprintf(page.path, sizeof page.path, "%s", path);
    buf_printf(&page.body, "<!DOCTYPE html><html lang=en><meta charset=utf-8><title>%s</title>%s%s",
               path + 1, bench_tell, head);
    vec_push(pages, page);
    return &vec_last(pages).body;
}

/**
 * Add a page of a heading and two paragraphs.
 * @param pages (BenchPages*)
 * @return (void)
 */
static void bench_small(BenchPages* pages) {
    u32 state = 1;
    Buf* out = bench_page(pages, "/small", "<style>body{font:16px sans-serif;margin:40px}</style>");
    buf_puts(out, S("<body><h1>A small page</h1>"));
    for (int i = 0; i < 2; i++) {
        buf_puts(out, S("<p>"));
        bench_sentence(out, &state, 30);
        buf_puts(out, S("<a href=/small>more</a></p>"));
    }
}

/**
 * Add an article of about 24,000 words with headings, links, lists and quotes.
 * @param pages (BenchPages*)
 * @return (void)
 */
static void bench_article(BenchPages* pages) {
    u32 state = 2;
    Buf* out  = bench_page(pages, "/article",
                           "<style>body{font:18px/1.6 Georgia,serif;max-width:44em;margin:auto}"
                            "h2{font:600 24px sans-serif}blockquote{border-left:3px solid #aaa;"
                            "padding-left:1em;color:#555}a{color:#06c}</style>");
    buf_puts(out, S("<body><h1>A long article</h1>"));
    for (int i = 0; i < 400; i++) {
        if (i % 8 == 0)
            buf_printf(out, "<h2 id=s%d>Section %d</h2>", i / 8, i / 8 + 1);
        const char* tag = i % 11 == 5 ? "blockquote" : i % 7 == 3 ? "li" : "p";
        buf_printf(out, "<%s>", tag);
        for (int k = 0; k < 3; k++)
            bench_sentence(out, &state, 14);
        buf_printf(out, "<a href=#s%d>a link</a> and <em>stress</em>, ", i / 9);
        bench_sentence(out, &state, 14);
        buf_printf(out, "</%s>", tag);
    }
}

/**
 * Add a table of BENCH_ROWS rows with six columns whose widths follow the contents.
 * @param pages (BenchPages*)
 * @return (void)
 */
static void bench_table(BenchPages* pages) {
    u32 state = 3;
    Buf* out  = bench_page(pages, "/table",
                           "<style>body{font:13px sans-serif}table{border-collapse:collapse}"
                            "td,th{border:1px solid #ccc;padding:2px 8px}"
                            "tr:nth-child(even){background:#f4f4f8}td.n{text-align:right}</style>");
    buf_puts(out, S("<body><table><thead><tr><th>No<th>Name<th>Text<th>Count<th>Price<th>State"
                    "</thead><tbody>"));
    for (int i = 0; i < BENCH_ROWS; i++) {
        buf_printf(out, "<tr><td class=n>%d<td><b>Row %d</b><td>", i, i * 7);
        bench_sentence(out, &state, 3 + (int)(bench_random(&state) % 4));
        buf_printf(out, "<td class=n>%u<td class=n>%u.%02u<td>%s", bench_random(&state) % 10000,
                   bench_random(&state) % 900, bench_random(&state) % 100,
                   i % 3 ? "open" : "closed");
    }
    buf_puts(out, S("</table>"));
}

/**
 * Add a style sheet of 3,000 rules and a page of 3,000 elements that it styles.
 * @param pages (BenchPages*)
 * @return (void)
 */
static void bench_heavy(BenchPages* pages) {
    static const char* const looks[] = {"padding:calc(var(--gap)*%d/9) 4px;color:hsl(%d 60%% 35%%)",
                                        "border-radius:%dpx;box-shadow:0 1px %dpx #0003",
                                        "background:linear-gradient(%ddeg,#fff,hsl(%d 70%% 92%%))",
                                        "margin:%dpx 2px;border:1px solid hsl(%d 40%% 70%%)",
                                        "letter-spacing:calc(%dpx/40);opacity:calc(.9 + .0001*%d)"};
    static const char* const shapes[] = {".a%d .b%d", ".a%d>.k%d:nth-child(2n+1)", ".a%d .c%d span",
                                         "div.k%d:not(.b%d) b", ".k%d:hover .c%d"};
    BenchPage sheet                   = {.type = "text/css", .path = "/heavy.css"};
    buf_puts(&sheet.body, S(":root{--gap:9px}body{font:14px sans-serif;margin:8px}"
                            ".row{display:flex;flex-wrap:wrap;gap:4px}"
                            ".grid{display:grid;grid-template-columns:repeat(4,1fr);gap:4px}"));
    u32 state = 4;
    for (int i = 0; i < 3000; i++) {
        buf_printf(&sheet.body, shapes[i % 5], (int)(bench_random(&state) % 60),
                   (int)(bench_random(&state) % 60));
        buf_putc(&sheet.body, '{');
        buf_printf(&sheet.body, looks[bench_random(&state) % 5],
                   1 + (int)(bench_random(&state) % 9),
                   1 + (int)(bench_random(&state) % 12) * (i % 5 < 4 ? 1 : 2));
        buf_putc(&sheet.body, '}');
    }
    vec_push(pages, sheet);
    Buf* out = bench_page(pages, "/heavy", "<link rel=stylesheet href=/heavy.css>");
    buf_puts(out, S("<body>"));
    for (int i = 0; i < 100; i++) {
        buf_printf(out, "<section class='%s a%d'>", i % 2 ? "row" : "grid", i % 60);
        for (int k = 0; k < 10; k++)
            buf_printf(out, "<div class='b%d k%d'><div class=c%d><span>Cell %d</span> </div></div>",
                       (i + k) % 60, (i * k) % 60, (i + 3 * k) % 60, i * 10 + k);
        buf_puts(out, S("</section>"));
    }
}

/**
 * Add BENCH_IMAGES pictures of 480 by 320, PNG and JPEG in turn, and a page that shows them all.
 * @param pages (BenchPages*)
 * @return (void)
 */
static void bench_images(BenchPages* pages) {
    Surface* s = surface_new(480, 320);
    for (int i = 0; i < BENCH_IMAGES; i++) {
        u32 state = (u32)i + 5;
        for (int y = 0; y < s->h; y++)
            for (int x = 0; x < s->w; x++) {
                u32 noise = bench_random(&state) & 15, r = (u32)(x * 200 / s->w) + noise,
                    g = (u32)(y * 200 / s->h) + noise, b = (u32)(((x ^ y) + i * 9) & 127) + noise;
                s->px[y * s->stride + x] = 0xff000000u | r << 16 | g << 8 | b;
            }
        BenchPage picture = {.type = i % 2 ? "image/jpeg" : "image/png"};
        snprintf(picture.path, sizeof picture.path, "/picture%d", i);
        if (i % 2 ? !jpeg_encode(s, 80, &picture.body) : !png_encode(s, &picture.body))
            panic("cannot make picture %d", i);
        vec_push(pages, picture);
    }
    surface_free(s);
    Buf* out = bench_page(pages, "/images", "<style>img{width:150px;height:100px}</style>");
    buf_puts(out, S("<body>"));
    for (int i = 0; i < BENCH_IMAGES; i++)
        buf_printf(out, "<img elementtiming=picture src=/picture%d alt=''>\n", i);
}

/**
 * Add the page that runs one of bench_kernels, the one numbered k in its address, once and then for
 * at least four times 8 ms and 300 ms. It reports the first round, the median time of a round in
 * those stretches, which are long because a page's clock may have steps of 0.1 ms, and the value
 * returned.
 * @param pages (BenchPages*)
 * @return (void)
 */
static void bench_compute(BenchPages* pages) {
    Buf* out = bench_page(pages, "/bench", "");
    buf_puts(out, S("<body><script>const kernels=["));
    for (size_t i = 0; i < ARRAY_LEN(bench_kernels); i++)
        buf_printf(out, "()=>{%s},\n", bench_kernels[i].code);
    buf_puts(
        out,
        S("];addEventListener('load',()=>setTimeout(()=>{"
          "const run=kernels[new URLSearchParams(location.search).get('k')],t=[];let sum,left=300;"
          "const round=()=>{const a=performance.now();let d,k=0;do{sum=run();k++;"
          "d=performance.now()-a}while(t.length&&d<8);t.push(d/k);left-=d;"
          "if(t.length<5||left>0){setTimeout(round);return}"
          "const first=t.shift();t.sort((x,y)=>x-y);"
          "tell('bench','&first='+first+'&median='+t[t.length>>1]+'&sum='+sum)};round()},50))"
          "</script>"));
}

/**
 * Add a page that goes on doing something: "going()" of its script is called once after the load
 * event. Asked with frames=1 it also counts its frames over 6 s, which are reported as "bench".
 * @param pages (BenchPages*)
 * @param path (const char*)
 * @param style (const char*) a style sheet
 * @param going (const char*) statements
 * @return (Buf*) for the rest of the body
 */
static Buf* bench_going(BenchPages* pages, const char* path, const char* style, const char* going) {
    Buf* out = bench_page(pages, path, "");
    buf_printf(out,
               "<style>body{font:16px sans-serif}%s</style><body><script>"
               "addEventListener('load',()=>{{%s}let n=0;const a=performance.now();"
               "const count=()=>{n++;const t=performance.now()-a;if(t<6000)"
               "requestAnimationFrame(count);else tell('bench','&rate='+n*1000/t)};"
               "if(location.search.includes('frames=1'))requestAnimationFrame(count)})</script>",
               style, going);
    return out;
}

/**
 * Add the pages of bench_energy.h: boxes that style sheets move, a text that a script scrolls, one
 * that a script changes with every frame, and a clock.
 * @param pages (BenchPages*)
 * @return (void)
 */
static void bench_moving(BenchPages* pages) {
    u32 state = 6;
    Buf* out  = bench_going(pages, "/boxes",
                            "@keyframes go{to{transform:translate(500px,300px) rotate(1turn)}}"
                             "i{position:absolute;width:90px;height:90px;border-radius:12px;"
                             "background:linear-gradient(#36c,#9cf);"
                             "animation:go 3s ease-in-out infinite alternate}",
                            "");
    for (int i = 0; i < 12; i++)
        buf_printf(out, "<i style='left:%dpx;top:%dpx;animation-delay:-%dms'></i>", i % 4 * 110,
                   i / 4 * 110, i * 230);
    out = bench_going(
        pages, "/scrolled", "body{max-width:44em;margin:auto;line-height:1.6}",
        "let y=0;const go=()=>{scrollTo(0,y=(y+6)%8000);requestAnimationFrame(go)};go()");
    for (int i = 0; i < 200; i++) {
        buf_puts(out, S("<p>"));
        bench_sentence(out, &state, 40);
        buf_puts(out, S("</p>"));
    }
    out = bench_going(pages, "/bars", "b{display:block;height:20px;margin:4px;background:#c63}",
                      "const all=[...document.querySelectorAll('b')];let n=0;const go=()=>{n++;"
                      "all.forEach((b,i)=>{b.style.width=100+(n*3+i*37)%700+'px';"
                      "b.textContent=n+i});requestAnimationFrame(go)};go()");
    for (int i = 0; i < 25; i++)
        buf_puts(out, S("<b></b>"));
    out = bench_going(pages, "/clock", "",
                      "setInterval(()=>document.getElementById('at').textContent="
                      "new Date().toISOString().slice(11,19),1000)");
    buf_puts(out, S("<h1 id=at>-</h1><p>"));
    bench_sentence(out, &state, 60);
}

/**
 * Add pages with 30 frames, as pages with many advertisements have: of a few sites, and each of a
 * site of its own.
 * @param pages (BenchPages*)
 * @return (void)
 */
static void bench_framed(BenchPages* pages) {
    static const char* const path[] = {"/frames3", "/frames30"};
    for (size_t i = 0; i < ARRAY_LEN(path); i++)
        buf_printf(bench_page(pages, path[i], "<style>iframe{width:300px;height:180px}</style>"),
                   "<body><script>for(let i=0;i<30;i++)document.write(`<iframe src='//frame${i%%%d}"
                   ".localhost:${location.port}/small'></iframe>`)</script>",
                   i ? 30 : 3);
}

/**
 * Make all pages, style sheets and pictures.
 * @param pages (BenchPages*)
 * @return (void)
 */
static void bench_pages_make(BenchPages* pages) {
    bench_small(pages);
    bench_article(pages);
    bench_table(pages);
    bench_heavy(pages);
    bench_images(pages);
    bench_compute(pages);
    bench_moving(pages);
    bench_framed(pages);
}
#endif
