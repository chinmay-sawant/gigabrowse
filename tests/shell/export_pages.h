#ifndef EXPORT_PAGES_H
#define EXPORT_PAGES_H

typedef struct ExportPage {
    const char *name, *url, *html;
    bool article;
} ExportPage;

#define LONG_1                                                                                     \
    "The keeper climbed the stairs every evening, lit the lamp, and wrote in the book what the "   \
    "weather had been, how much oil was left, and which ships had passed since the morning."
#define LONG_2                                                                                     \
    "Nobody had asked for the book, and nobody read it, until the archive of the port was moved "  \
    "to the new building and two students found eleven crates of it behind a wall."
#define LONG_3                                                                                     \
    "What they had in their hands was the longest record of the weather on that coast, kept by "   \
    "nine people over a hundred and four years, with only three days missing in all that time."

static const ExportPage export_pages[] = {
    {"article", "https://news.example/2026/lighthouse?utm_source=feed",
     "<!doctype html><title>The book of the lighthouse | Harbour News</title>"
     "<meta name=author content='Ada Quill'>"
     "<meta property='article:published_time' content='2026-03-04T08:00:00Z'>"
     "<nav><ul><li><a href=/>Home</a><li><a href=/sport>Sport</a><li><a href=/tv>TV</a></ul></nav>"
     "<main><article><h1>The book of the lighthouse</h1>"
     "<p class=byline>By Ada Quill</p>"
     "<p>" LONG_1 " It is <em>the</em> story of <strong>one</strong> building.</p>"
     "<figure><img src=/pics/tower.jpg width=800 height=500 alt='The tower [at dusk]'>"
     "<figcaption>The tower at dusk. Photo: B. Lens</figcaption></figure>"
     "<p>" LONG_2 " <a href='https://archive.example/crates?id=11&utm_campaign=x&fbclid=123'>The "
     "crates</a> are open to all.</p>"
     "<div class=ad>Advertisement: buy boats</div>"
     "<h2>A hundred years<a class=anchor href='#years' aria-label=link>#</a></h2>"
     "<p>" LONG_3 "</p>"
     "<blockquote><p>One does not write for somebody. One writes because it is evening.</p>"
     "<p>\xE2\x80\x94 the fourth keeper</p></blockquote>"
     "<ul><li>Nine keepers</li><li>104 years<ul><li>1899 to 1950, on paper</li><li>1951 to 2003, "
     "by machine</li></ul></li><li>3 missing days</li></ul>"
     "<p>" LONG_1 " " LONG_2 "</p><p>" LONG_3 " " LONG_1 "</p><p>" LONG_2 " " LONG_3 "</p>"
     "<p>" LONG_1 "</p></article>"
     "<aside><h3>More</h3><p><a href=/a>Ten boats you must see</a></p></aside></main>"
     "<footer>Imprint</footer>",
     true},
    {"docs", "https://docs.example/guide/queue",
     "<!doctype html><title>Queues</title>"
     "<style>.sr{position:absolute;width:1px;height:1px;overflow:hidden}pre code{display:block}"
     ".kw{font-weight:700}</style>"
     "<div class=layout><div class=main><h1 id=queues>Queues<a href='#queues'>\xC2\xB6</a></h1>"
     "<p>A queue hands out work with <code>queue.take()</code> and <code>a `quoted` name</code>."
     "</p><div class='highlight-source-python'><pre><span class=kw>from</span> queue <span "
     "class=kw>import</span> Queue\n\n<span class=kw>def</span> run(q):\n    while True:\n        "
     "job = q.take()  # &lt;blocks&gt;\n        job[0](*job[1:])\n</pre></div>"
     "<div class=tabs><button>Copy</button><span class=sr>Copied to the clipboard</span></div>"
     "<h2>In C</h2><pre><code class='hljs language-c'><span class=line>int main(void) {</span>\n"
     "<span class=line>    puts(\"```\");</span>\n<span class=line>}</span></code></pre>"
     "<h2>Options</h2><table><thead><tr><th>Name<th>Default<th align=right>Since</thead>"
     "<tbody><tr><td><code>size</code><td><code>0 | none</code><td align=right>1.0"
     "<tr><td><code>*args</code><td>\xE2\x80\x94<td align=right>2.1</table>"
     "<ol><li>Make a queue.<pre>q = Queue()</pre></li><li>Start workers:<ol><li>one for a "
     "processor</li><li>one more</li></ol></li></ol><ol start=5><li>Go on at five</li></ol>"
     "<p><strong>Note:</strong> <kbd>Ctrl</kbd>+<kbd>C</kbd> ends it.<br>Use --force "
     "with care.</p></div></div>",
     false},
    {"encyclopedia", "https://wiki.example/wiki/Lighthouse",
     "<!doctype html><title>Lighthouse - Wiki</title>"
     "<style>.mw-hide{display:none}</style>"
     "<div id=content><h1>Lighthouse</h1>"
     "<table class='infobox vcard'><tr><th colspan=2>Lighthouse of Alexandria<tr><td colspan=2>"
     "<img src=//img.example/lh.jpg width=220 height=300 alt=Drawing><tr><th>Height<td>103 m"
     "<tr><th>Built<td>280 BC</table>"
     "<p>A <b>lighthouse</b> is a <a href=/wiki/Tower title=Tower>tower</a> that sends out "
     "light.<sup id=cite_ref-1 class=reference><a href='#cite_note-1'>[1]</a></sup> " LONG_1 "</p>"
     "<p>" LONG_2 "<sup class=reference><a href='#cite_note-2'>[2]</a></sup> " LONG_3
     "<sup class=reference><a href='#cite_note-1'>[1]</a></sup></p>"
     "<h2><span class=mw-headline id=Range>Range</span><span class=mw-editsection>[<a "
     "href='/w/index.php?title=Lighthouse&amp;action=edit'>edit</a>]</span></h2>"
     "<p>The range <i>d</i> in km for a height <i>h</i> is <span class=mwe-math-element><img "
     "class='mwe-math-fallback-image-inline' src=/math/x.svg width=90 height=20 "
     "alt='{\\displaystyle d=3.57{\\sqrt {h}}}'></span>, about 36 km for 103 m. " LONG_1
     "</p><p>" LONG_2 " " LONG_3 "</p><p>" LONG_1 " " LONG_2 "</p>"
     "<h2>References</h2><ol class=references><li id=cite_note-1><b><a "
     "href='#cite_ref-1'>^</a></b> <span class=reference-text><cite>Crompton, S. (1999). <a "
     "href='https://books.example/crompton'>The Lighthouse Book</a></cite>. p. 7.</span></li>"
     "<li id=cite_note-2><b><a href='#cite_ref-2'>^</a></b> <span class=reference-text>Port "
     "archive, crate 4.</span></li></ol>"
     "<p class=mw-hide>Hidden categories</p></div>",
     true},
    {"forum", "https://forum.example/t/42",
     "<!doctype html><title>Lamp does not turn - Forum</title>"
     "<div class=topic><h1><a href=/t/42>Lamp does not turn</a></h1>"
     "<div class=post><div class=user><a href=/u/ann>ann</a> \xC2\xB7 <time>2 days ago</time>"
     "</div><div class=body><p>Since the update my lamp says <code>E_NO_OIL</code>. Tried:</p>"
     "<ul class=task><li><input type=checkbox checked disabled> new oil</li><li><input "
     "type=checkbox disabled> new wick</li></ul><p>Any ideas? * please * :)</p></div></div>"
     "<div class=post><div class=user><a href=/u/bob>bob</a></div><div class=body>"
     "<blockquote>Since the update my lamp says E_NO_OIL<blockquote>older words</blockquote>"
     "</blockquote><p>1. That is known.</p><p># fix<br>- see <a href='/t/7#p3'>#7</a><br>+1 from "
     "me &lt;script&gt;alert(1)&lt;/script&gt;</p><p><s>Wait for 2.1</s> Fixed in 2.0.1.</p>"
     "</div></div></div>",
     false},
    {"recipe", "https://cook.example/bread",
     "<!doctype html><title>Bread in a pot</title>"
     "<h1>Bread in a pot</h1><p>Ready in 3\xC2\xBD hours, for 4 people.</p>"
     "<div class=grid><h2>Ingredients</h2><ul><li><span>400</span> <span>g</span> flour</li>"
     "<li>1/4 tsp yeast</li><li>H<sub>2</sub>O, 300 ml at 30\xC2\xB0</li></ul>"
     "<h2>Steps</h2><ol><li><p>Mix all of it.</p><p>Do <b>not</b> knead.</p></li>"
     "<li><p>Wait. <img src=/pot.jpg width=600 height=400 alt='A pot [hot]'></p></li></ol>"
     "<dl><dt>Energy</dt><dd>240 kcal</dd><dt>Salt</dt><dd>1.2 g</dd></dl></div>"
     "<details><summary>Can I freeze it?</summary><p>Yes, for a month.</p></details>"
     "<details open><summary>And rye?</summary><p>Up to a third.</p></details>",
     false},
    {"shop", "https://shop.example/lamp",
     "<!doctype html><title>Storm lamp</title>"
     "<style>.old{text-decoration:line-through}.off{visibility:hidden}</style>"
     "<div class=product><img src=/lamp.jpg width=500 height=500 alt='Storm lamp, brass'>"
     "<h1>Storm lamp</h1><div class=price><del>$49.90</del> <ins>$39.90</ins> <span class=off>You "
     "were seen</span></div><div>In stock \xE2\x80\x93 ships in <b>2</b> days</div>"
     "<button>Add to cart</button><select><option>Brass<option>Steel</select>"
     "<h2>Data</h2><table><tr><th scope=row>Weight</th><td>1.2 kg</td></tr><tr><th "
     "scope=row>Oil</th><td>300 ml</td></tr></table>"
     "<a class=card href='/wick?ref=lamp'><h3>Wick</h3><p>Lasts 40 hours</p></a>"
     "<a href='javascript:track()'>Compare</a> <a href='data:text/html,x'>Leaflet</a></div>",
     false},
    {"results", "https://sport.example/table",
     "<!doctype html><title>Table</title><h1>Results</h1>"
     "<table><caption>Season 2026</caption><thead><tr><th rowspan=2>Team<th colspan=2>Goals"
     "<th rowspan=2>Diff<tr><th>For<th>Against</thead><tbody>"
     "<tr><td><a href=/t/north>North</a><td>41<td>12<td>+29"
     "<tr><td>South<br>(champion)<td>30<td rowspan=2>30<td>0"
     "<tr><td>East | West<td>11<td>-19</tbody><tfoot><tr><td>Sum<td>82<td>72<td>=B2-C2</tfoot>"
     "</table>",
     false},
    {"arabic", "https://ar.example/x",
     "<!doctype html><html lang=ar dir=rtl><title>\xD9\x85\xD9\x86\xD8\xA7\xD8\xB1\xD8\xA9</title>"
     "<h1>\xD8\xA7\xD9\x84\xD9\x85\xD9\x86\xD8\xA7\xD8\xB1\xD8\xA9</h1><p>\xD9\x83\xD8\xAA\xD8\xA8 "
     "<b>\xD8\xA7\xD9\x84\xD8\xAD\xD8\xA7\xD8\xB1\xD8\xB3</b> \xD9\x83\xD9\x84 "
     "\xD9\x84\xD9\x8A\xD9\x84\xD8\xA9\xD8\x8C \xD9\x88 <a href=/a>HTML 5</a>.</p><table><tr><th>"
     "\xD8\xA7\xD8\xB3\xD9\x85<th>\xD8\xB9\xD8\xAF\xD8\xAF<tr><td>\xD8\xB2\xD9\x8A\xD8\xAA<td>"
     "\xD9\xA1\xD9\xA2</table>",
     false},
    {"chinese", "https://zh.example/x",
     "<!doctype html><html lang=zh><title>\xE7\x81\xAF\xE5\xA1\x94</title><h1>\xE7\x81\xAF\xE5\xA1"
     "\x94</h1><p>\xE5\xAE\x88\xE5\xA1\x94\xE4\xBA\xBA<b>\xE2\x80\x9C\xE6\xAF\x8F\xE5\xA4\xA9\xE2"
     "\x80\x9D</b>\xE8\xAE\xB0\xE5\xBD\x95\xE5\xA4\xA9\xE6\xB0\x94\xEF\xBC\x8C\n\xE4\xBB\x8E\xE4"
     "\xB8\x8D<em>\xE9\x97\xB4\xE6\x96\xAD</em>\xE3\x80\x82</p><ul><li>\xE4\xB8\x80</li><li>\xE4"
     "\xBA\x8C</li></ul>",
     false},
    {"table layout", "https://old.example/",
     "<!doctype html><title>Old site</title><table width=100%><tr><td valign=top><h2>Menu</h2><ul>"
     "<li><a href=a.html>A</a></ul></td><td><h1>Welcome</h1><font size=2>Text in a "
     "table.<p>More text.</font><table border=1><tr><th>x<th>y<tr><td>1<td>2</table></td></tr>"
     "</table><center>\xC2\xA9 1998</center>",
     false},
};
#endif
