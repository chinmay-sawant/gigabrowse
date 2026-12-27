#include "../test.h"
#include "js.h"

static JSRuntime* rt;
static JSContext* cx;
static Arena ar;

/**
 * Evaluate a script and return its value or "throws ..." as text in the arena.
 * @param src (const char*)
 * @return (Str)
 */
static Str show(const char* src) {
    JSValue v = js_eval(cx, str_c(src), S("t.js"), 1, 0);
    if (js_is_exception(v)) {
        v = js_take_exception(cx);
        return arena_printf(&ar, "throws " STR_FMT, STR_ARG(js_to_str(cx, v, &ar)));
    }
    return js_to_str(cx, v, &ar);
}

#define EV(src, want) CHECK_STR(show(src), S(want))

/**
 * Check number, plural, date, relative time, list and duration formats in several locales.
 * @return (void)
 */
static void formats(void) {
    EV("['en','de','fr','de-CH','hi','ar-EG','ja-u-nu-hanidec'].map(l => "
       "(-1234567.891).toLocaleString(l)).join(' ')",
       "-1,234,567.891 -1.234.567,891 -1\u202F234\u202F567,891 -1'234'567.891 -12,34,567.891 "
       "\u061C-\u0661\u066C\u0662\u0663\u0664\u066C\u0665\u0666\u0667\u066B\u0668\u0669\u0661 "
       "-一,二三四,五六七.八九一");
    EV("(0.255).toLocaleString('en', {style: 'percent', maximumFractionDigits: 1}) + "
       "(1e15).toLocaleString('en', {notation: 'compact', compactDisplay: 'long'}) + "
       "999999n.toLocaleString('en', {notation: 'compact'})",
       "25.5%1000 trillion1M");
    EV("new Intl.NumberFormat('en', {style: 'currency', currency: 'JPY', currencySign: "
       "'accounting'}).format(-1234.5)",
       "(\u00A51,235)");
    EV("['en-FR', 'en-DE', 'en-AT', 'fr', 'tr'].map(l => ['EUR', 'TRY'].map(c => new "
       "Intl.NumberFormat(l, {style: 'currency', currency: c, currencySign: "
       "'accounting'}).format(-1234.5)).join()).join(' ')",
       "-\u20AC1,234.50,-1\u202F234,50\u00A0TRY -\u20AC1,234.50,-1.234,50\u00A0TRY "
       "-\u20AC\u00A01.234,50,-TRY\u00A01.234,50 "
       "(1\u202F234,50\u00A0\u20AC),(1\u202F234,50\u00A0TRY) (\u20AC1.234,50),-\u20BA1.234,50");
    EV("new Intl.NumberFormat('en', {style: 'unit', unit: 'kilometer-per-hour', unitDisplay: "
       "'long'}).formatRange(3, 5)",
       "3\u20135 kilometers per hour");
    EV("new Intl.NumberFormat('en').format('123456789012345678901234567890.5')",
       "123,456,789,012,345,678,901,234,567,890.5");
    EV("['ar','en','pl','ja'].map(l => [0, 1, 2, 3, 11, 100, 1.5].map(n => new "
       "Intl.PluralRules(l).select(n)).join()).join(' ')",
       "zero,one,two,few,many,other,other other,one,other,other,other,other,other "
       "many,one,few,few,many,many,other other,other,other,other,other,other,other");
    EV("['en','de','ja','ko'].map(l => new Date(0).toLocaleString(l, {timeZone: 'UTC', dateStyle: "
       "'long', timeStyle: 'short'})).join(' | ')",
       "January 1, 1970 at 12:00 AM | 1. Januar 1970 um 00:00 | 1970年1月1日 0:00 | 1970년 1월 1일 "
       "오전 12:00");
    EV("new Intl.DateTimeFormat('en', {dateStyle: 'medium', timeZone: "
       "'Asia/Tokyo'}).formatRange(0, 864e5 * 40)",
       "Jan 1\u2009\u2013\u2009Feb 10, 1970");
    EV("new Intl.DateTimeFormat('en', {timeZone: 'America/New_York', timeZoneName: 'long', hour: "
       "'numeric'}).format(1720000000000)",
       "5 AM Eastern Daylight Time");
    EV("new Intl.RelativeTimeFormat('fr', {numeric: 'auto'}).format(-1, 'day') + new "
       "Intl.RelativeTimeFormat('ru').format(5, 'hour')",
       "hierчерез 5 часов");
    EV("new Intl.ListFormat('es').format(['a', 'b', 'islas']) + new "
       "Intl.ListFormat('es').format(['b', 'islas'])",
       "a, b e islasb e islas");
    EV("new Intl.DurationFormat('en', {style: 'digital', fractionalDigits: 2}).format({hours: 1, "
       "minutes: 2, milliseconds: 5999})",
       "1:02:05.99");
    EV("new Intl.DurationFormat('ar', {style: 'long'}).format('PT2H')", "ساعتان");
    EV("new Intl.DisplayNames('en', {type: 'language'}).of('zh-Hant-TW') + new "
       "Intl.DisplayNames('de', {type: 'region'}).of('JP')",
       "Chinese (Traditional, Taiwan)Japan");
    EV("[...new Intl.Segmenter('en', {granularity: 'word'}).segment('Hi, 3.5 cats')].filter(s => "
       "s.isWordLike).map(s => s.segment).join('|')",
       "Hi|3.5|cats");
    EV("Intl.getCanonicalLocales(['en-a-b-us']).join()",
       "throws RangeError: Incorrect locale information provided: en-a-b-us");
    EV("Intl.getCanonicalLocales(['EN-us-U-ca-ISLAMICC', 'iw', 'cel-gaulish']).join()",
       "en-US-u-ca-islamic-civil,he,xtg");
}

/**
 * Check sorting and comparing by locale, sensitivity and numbers, and its speed.
 * @return (void)
 */
static void collation(void) {
    EV("['z','a','Z','A','\u00E4','\u00C4','10','9','_'].sort(new "
       "Intl.Collator('de').compare).join('')",
       "_109aAäÄzZ");
    EV("['z','ä','å','ö','a'].sort(new Intl.Collator('sv').compare).join('')", "azåäö");
    EV("['a10','a9','a010','a1'].sort(new Intl.Collator('en', {numeric: true}).compare).join()",
       "a1,a9,a10,a010");
    EV("['cote','cot\u00E9','c\u00F4te','c\u00F4t\u00E9'].sort(new "
       "Intl.Collator('fr-CA').compare).join()",
       "cote,côte,coté,côté");
    EV("['chico','cz','dama','llama','luz'].sort(new Intl.Collator('es-u-co-trad').compare).join()",
       "cz,chico,dama,luz,llama");
    EV("['base','accent','case','variant'].map(s => ['\u00E0', 'A', 'b'].map(x => new "
       "Intl.Collator('en', {sensitivity: s}).compare('a', x)).join('')).join()",
       "00-1,-10-1,0-1-1,-1-1-1");
    EV("['ア','あ','亜','愛','z','α'].sort(new Intl.Collator('ja').compare).join('')",
       "zアあ亜愛α");
    EV("'a\u0301'.localeCompare('\u00E1') + 'I'.toLocaleLowerCase('tr') + "
       "'i'.toLocaleUpperCase('az')",
       "0ıİ");
    EV("(() => { const a = 'ab\u0323\u0301'.repeat(100000), t = Date.now(); a.localeCompare(a + "
       "'c'); return Date.now() - t < 2000; })()",
       "true");
    EV("(() => { const a = 'a' + '\u0301\u0323'.repeat(100000), t = Date.now(); a.localeCompare(a "
       "+ 'c', 'vi'); return Date.now() - t < 4000; })()",
       "true");
}

/**
 * Check Temporal arithmetic, rounding, calendars, time zones and limits.
 * @return (void)
 */
static void temporal(void) {
    EV("Temporal.PlainDate.from('2024-01-31').add({months: 1}) + ''",
       "throws TypeError: Use Temporal.PlainDate.compare() to compare");
    EV("String(Temporal.PlainDate.from('2024-01-31').add({months: 1}))", "2024-02-29");
    EV("String(Temporal.ZonedDateTime.from('2024-03-10T01:30[America/New_York]').add({hours: 1}))",
       "2024-03-10T03:30:00-04:00[America/New_York]");
    EV("Temporal.ZonedDateTime.from('2024-11-03[America/New_York]').hoursInDay", "25");
    EV("String(Temporal.PlainDateTime.from('2020-02-29T10:00').until('2024-02-28T09:59', "
       "{largestUnit: 'year', smallestUnit: 'month', roundingMode: 'ceil'}))",
       "P4Y");
    EV("Temporal.Duration.from('P1Y').total({unit: 'day', relativeTo: '2024-01-01'}) + "
       "Temporal.Duration.from({nanoseconds: 1}).total('hour')",
       "366.0000000000003");
    EV("String(Temporal.Duration.from({seconds: Number.MAX_SAFE_INTEGER, nanoseconds: "
       "999999999}).round('microsecond'))",
       "throws RangeError: Duration is out of range");
    EV("String(Temporal.PlainTime.from('02:47:54').round({smallestUnit: 'second', "
       "roundingIncrement: 4, roundingMode: 'halfEven'}))",
       "02:47:56");
    EV("(d => [d.year, d.monthCode, d.day, "
       "d.era].join())(Temporal.PlainDate.from('2024-02-10').withCalendar('hebrew'))",
       "5784,M05L,1,am");
    EV("(d => [d.year, d.month, d.day, d.era, "
       "d.eraYear].join())(Temporal.PlainDate.from('2019-05-01[u-ca=japanese]'))",
       "2019,5,1,reiwa,1");
    EV("Temporal.PlainDate.from('2024-02-10').withCalendar('chinese').monthCode + "
       "String(Temporal.PlainMonthDay.from({calendar: 'chinese', monthCode: 'M01L', day: 1}))",
       "M011972-02-15[u-ca=chinese]");
    EV("Temporal.PlainDate.from('2024-07-04').toLocaleString('en', {dateStyle: 'full'}) + "
       "Temporal.PlainTime.from('15:00').toLocaleString('de')",
       "Thursday, July 4, 202415:00:00");
    EV("String(new Date(1e12).toTemporalInstant()) + new "
       "Date(1e12).toTemporalInstant().epochNanoseconds",
       "2001-09-09T01:46:40Z1000000000000000000");
    EV("(() => { const t = Date.now(), a = "
       "Temporal.PlainDate.from('-271821-04-19').withCalendar('hebrew'); "
       "a.until(Temporal.PlainDate.from('+275760-09-13').withCalendar('hebrew'), {largestUnit: "
       "'month'}); return Date.now() - t < 1000; })()",
       "true");
}

/**
 * Every parser takes mutated strings: the sanitizers watch, and what a type prints must read back
 * as the same value.
 * @return (void)
 */
static void fuzz(void) {
    EV("(() => { let seed = 99; const R = n => { seed ^= seed << 13; seed ^= seed >>> 17; seed ^= "
       "seed << 5; return (seed >>> 0) % n; }, pick = a => a[R(a.length)];"
       "const S = ['2020-02-29T12:34:56.789012345+01:00[Europe/Berlin]', '20200229T123456,5-0330', "
       "'+002020-12-31T23:59:60Z', '-271821-04-20T00:00Z', "
       "'1976-11-18T15:23:30.1[UTC][u-ca=hebrew]', 'T1234', '--1214', '202112', "
       "'P1Y2M3W4DT5H6M7.123456789S',"
       " '-PT1.5H', '-08:00:00.5', 'en-Latn-US-u-ca-gregory-kf-upper-t-de-x-priv', "
       "'zh-Hant-u-nu-hanidec', 'sl-rozaj-biske', 'America/Argentina/Buenos_Aires', "
       "'123,456.7e-5', '\\ud800a\\u0301\\u1100\\u1161\\u4e00'], A = "
       "'0123456789-+:.,TtZzPYMWDHS[]!=/_ ua\\u0301\\ud801';"
       "const T = Temporal, round = C => s => { const v = C.from(s), t = String(v); if "
       "(String(C.from(t)) !== t) throw 'no round trip: ' + t; return t; };"
       "const F = [T.PlainDate, T.PlainDateTime, T.PlainTime, T.PlainYearMonth, T.PlainMonthDay, "
       "T.Instant, T.ZonedDateTime, T.Duration].map(round).concat(s => "
       "T.PlainDate.from('2020-01-01').withCalendar(s).monthCode, s => "
       "T.Now.zonedDateTimeISO(s).offset,"
       " s => new T.Duration(1, 1).round({largestUnit: 'days', relativeTo: s}), s => { const l = "
       "new Intl.Locale(s); return l.maximize().minimize().toString() + new Intl.DateTimeFormat(l, "
       "{dateStyle: 'full', timeStyle: 'full'}).format(0); }, s => new "
       "Intl.NumberFormat('en').format(s),"
       " s => new Intl.DateTimeFormat('en', {timeZone: s, timeZoneName: 'long'}).format(0), s => "
       "new Intl.DisplayNames('en', {type: pick(['language', 'region', 'script', "
       "'currency'])}).of(s), s => new Intl.NumberFormat('en', {style: 'unit', unit: s}).format(1),"
       " s => { const c = new Intl.Collator(pick(['en', 'ja', 'zh', 'ko', 'es-u-co-trad']), "
       "{numeric: !R(2), ignorePunctuation: !R(2)}), o = pick(S); if (c.compare(s, o) !== "
       "-c.compare(o, s) || c.compare(s, s)) throw 'collation order: ' + s; });"
       "let ok = 0; for (let i = 0; i < 6000; i++) { let s = pick(S); for (let m = R(4); m--;) { "
       "const p = R(s.length + 1); switch (R(4)) { case 0: s = s.slice(0, p) + pick(A) + "
       "s.slice(p); break; case 1: s = s.slice(0, p) + s.slice(p + 1); break;"
       " case 2: s = s.slice(0, p) + pick(A) + s.slice(p + 1); break; default: { const q = "
       "pick(S); s = s.slice(0, p) + q.slice(R(q.length)); } } } try { pick(F)(s); ok++; } catch "
       "(e) { if (typeof e === 'string') throw e; if (!(e instanceof RangeError)) throw s + ' ' + "
       "e; } }"
       "return ok > 500; })()",
       "true");
    EV("(() => { let seed = 7; const R = n => { seed ^= seed << 13; seed ^= seed >>> 17; seed ^= "
       "seed << 5; return (seed >>> 0) % n; }, C = ['iso8601', 'hebrew', 'chinese', 'persian', "
       "'islamic-umalqura', 'japanese', 'coptic'], Z = ['America/New_York', 'Australia/Lord_Howe', "
       "'Asia/Kolkata'];"
       "for (let i = 0; i < 1500; i++) { const c = C[R(7)], d = () => new Temporal.PlainDate(1901 "
       "+ R(190), 1 + R(12), 1 + R(28)).withCalendar(c), a = d(), b = d(), u = ['year', 'month', "
       "'week', 'day'][R(4)], t = a.until(b, {largestUnit: u});"
       " if (!a.add(t).equals(b)) return `${a} ${b} ${u} ${t}`; const x = new "
       "Temporal.ZonedDateTime(BigInt(R(4e9)) * 1000000007n, Z[R(3)]), y = new "
       "Temporal.ZonedDateTime(BigInt(R(4e9)) * 1000000007n, x.timeZoneId), z = x.until(y, "
       "{largestUnit: u});"
       " if (!x.add(z).equals(y)) return `${x} ${y} ${u} ${z}`; } return 'ok'; })()",
       "ok");
}

/**
 * Test Intl and Temporal, then fuzz what parses strings.
 * @return (int)
 */
int main(void) {
    setenv("TZ", "UTC", 1);
    rt = js_runtime_new();
    cx = js_context_new(rt);
    formats();
    collation();
    temporal();
    fuzz();
    js_context_free(cx);
    js_runtime_free(rt);
    arena_free(&ar);
    TEST_DONE();
}
