#include "net.h"
#include "shell.h"

/* clang-format off */
static const char* const hosts[] = {
    "2mdn.net", "adservice.google.com", "doubleclick.net", "google-analytics.com",
    "googleadservices.com", "googlesyndication.com", "googletagmanager.com",
    "googletagservices.com", "imasdk.googleapis.com", "app-measurement.com",
    "33across.com", "360yield.com", "3lift.com", "a-mo.net", "adcolony.com", "addthis.com",
    "adform.net", "adgrx.com", "adhese.com", "adition.com", "adkernel.com", "adman.gr", "admixer.net",
    "adnxs.com", "adnxs-simple.com", "adroll.com", "adsafeprotected.com", "adsrvr.org",
    "adsymptotic.com", "adtechus.com", "adtelligent.com", "advertising.com", "adyoulike.com",
    "agkn.com", "amazon-adsystem.com", "aniview.com", "appnexus.com", "apxlv.com",
    "bidswitch.net", "bidr.io", "bluekai.com", "bounceexchange.com", "buysellads.com",
    "buysellads.net", "carbonads.com", "carbonads.net", "casalemedia.com", "colossusssp.com",
    "connatix.com", "contextweb.com", "conversantmedia.com", "criteo.com", "criteo.net",
    "deepintent.com", "districtm.io", "dotomi.com", "e-planning.net", "emxdgt.com",
    "everesttech.net", "exoclick.com", "exponential.com", "eyeota.net", "fastclick.net",
    "flashtalking.com", "freewheel.tv", "fwmrm.net", "gammaplatform.com", "gumgum.com",
    "id5-sync.com", "indexww.com", "inmobi.com", "innovid.com", "intentiq.com", "inskinmedia.com",
    "jivox.com", "justpremium.com", "kargo.com", "lijit.com", "liadm.com", "lkqd.net",
    "loopme.me", "mathtag.com", "media.net", "mediavine.com", "mgid.com", "ml314.com",
    "moatads.com", "mookie1.com", "mopub.com", "nativo.com", "ntv.io", "omnitagjs.com",
    "onetag-sys.com", "onetag.com", "openx.net", "outbrain.com", "outbrainimg.com",
    "owneriq.net", "permutive.com", "permutive.app", "playground.xyz", "popads.net",
    "postrelease.com", "propellerads.com", "pubmatic.com", "pubmine.com", "pulsepoint.com",
    "quantcast.com", "quantserve.com", "raptive.com", "revcontent.com", "rfihub.com",
    "richaudience.com", "rlcdn.com", "rtbhouse.com", "rubiconproject.com", "seedtag.com",
    "serving-sys.com", "sharethrough.com", "sharethis.com", "simpli.fi", "smaato.net",
    "smartadserver.com", "smartclip.net", "sonobi.com", "sovrn.com", "spotx.tv",
    "spotxchange.com", "springserve.com", "stackadapt.com", "stickyadstv.com", "sundaysky.com",
    "taboola.com",
    "tapad.com", "teads.tv", "tidaltv.com", "tremorhub.com", "triplelift.com", "truoptik.com",
    "turn.com", "undertone.com", "unrulymedia.com", "vdopia.com", "vidazoo.com", "vidoomy.com",
    "w55c.net", "weborama.com", "weborama.fr", "yieldlab.net", "yieldlove.com", "yieldmo.com",
    "yieldoptimizer.com", "zedo.com", "zemanta.com", "zeotap.com",
    "ats.rlcdn.com", "crwdcntrl.net", "demdex.net", "exelator.com", "krxd.net", "liveramp.com",
    "lotame.com", "narrative.io", "omtrdc.net", "2o7.net", "pippio.com", "sitescout.com",
    "bombora.com", "6sc.co", "6sense.com", "clearbit.com", "clearbitscripts.com",
    "rb2b.com", "zoominfo.com", "leadfeeder.com", "lfeeder.com", "albacross.com",
    "amplitude.com", "branch.io", "app.link", "adjust.com", "appsflyer.com", "appsflyersdk.com",
    "chartbeat.com", "chartbeat.net", "clarity.ms", "clicktale.net", "contentsquare.net",
    "contentsquare.com", "crazyegg.com", "fullstory.com", "gemius.pl", "heapanalytics.com",
    "heap-api.com", "histats.com", "hotjar.com", "hotjar.io", "imrworldwide.com", "inspectlet.com",
    "keen.io", "kissmetrics.com", "kissmetrics.io", "logrocket.com", "logrocket.io", "lr-ingest.com",
    "lr-ingest.io", "luckyorange.com", "luckyorange.net", "matheranalytics.com", "mixpanel.com",
    "mouseflow.com", "mxpnl.com", "newrelic.com", "nr-data.net", "parsely.com", "parse.ly",
    "piano.io", "quantummetric.com", "scorecardresearch.com", "segment.com", "segment.io",
    "sessioncam.com", "smartlook.com", "snowplowanalytics.com", "statcounter.com", "tiqcdn.com",
    "tealiumiq.com", "webtrends.com", "webtrends-optimize.com", "woopra.com", "xiti.com",
    "yandex-team.ru", "mc.yandex.ru", "an.yandex.ru", "top-fwz1.mail.ru", "counter.yadro.ru",
    "hm.baidu.com", "pos.baidu.com", "cnzz.com", "umeng.com",
    "connect.facebook.net", "ads.linkedin.com", "px.ads.linkedin.com", "snap.licdn.com",
    "ads-twitter.com", "analytics.twitter.com", "ads.x.com", "analytics.tiktok.com",
    "sc-static.net", "tr.snapchat.com", "ct.pinterest.com", "alb.reddit.com",
    "bat.bing.com", "bat.bing.net", "ads.yahoo.com", "analytics.yahoo.com", "sp.analytics.yahoo.com",
    "ads.pubmatic.com", "attentivemobile.com", "attn.tv", "mczbf.com",
    "dpbolvw.net", "emjcd.com", "ftjcfx.com", "tqlkg.com",
};
/* clang-format on */

/**
 * Return the list as a map from host to itself.
 * @return (const Map*)
 */
static const Map* listed(void) {
    static Map m;
    if (!m.n)
        for (size_t i = 0; i < ARRAY_LEN(hosts); i++)
            map_set(&m, str_c(hosts[i]), (void*)(uintptr_t)hosts[i]);
    return &m;
}

/**
 * Tell whether the list names a host or a domain it is in.
 * @param host (Str)
 * @return (bool)
 */
static bool named(Str host) {
    while (host.n) {
        if (map_has(listed(), host))
            return true;
        ptrdiff_t dot = str_find_ch(host, '.');
        if (dot < 0)
            break;
        host = str_sub(host, (size_t)dot + 1, host.n);
    }
    return false;
}

/**
 * Tell whether a host only follows people across sites: the lists name it, or refuse it even to its
 * own pages. They do not do that to a site that also has frames elsewhere.
 * @param host (Str)
 * @return (bool)
 */
bool block_tracker(Str host) {
    Buf own = {0};
    buf_printf(&own, "https://" STR_FMT "/", STR_ARG(host));
    const bool is = named(host) || lists_ask(buf_str(&own), buf_str(&own), S("script")) > 0;
    buf_free(&own);
    return is;
}

/**
 * Tell whether the lists are against a request of a page. Documents pass, and so does what the
 * short list names when it is of the page's own site.
 * @param page (Str) address of the top page
 * @param url (Str)
 * @param dest (Str) destination of the request
 * @return (bool)
 */
bool block_wants(Str page, Str url, Str dest) {
    Str host = url_host_of(url), own = url_host_of(page);
    if (!host.n || !own.n || str_eq(dest, S("document")))
        return false;
    int answer = lists_ask(page, url, dest);
    if (answer || !named(host))
        return answer > 0;
    return !str_eq(psl_registrable_domain(host), psl_registrable_domain(own));
}

/**
 * Tell whether blocking is on for the site of a page.
 * @param page (Str)
 * @return (bool)
 */
bool block_on(Str page) {
    Str host = url_host_of(page), site = psl_registrable_domain(host);
    return app.prof.set.block && host.n && !map_has(&app.prof.set.unblocked, site.n ? site : host);
}

/**
 * Turn blocking on or off for the site of a page, and save the choice.
 * @param page (Str)
 * @param on (bool)
 * @return (void)
 */
void block_set_site(Str page, bool on) {
    Str host = url_host_of(page), site = psl_registrable_domain(host);
    if (!host.n)
        return;
    if (!site.n)
        site = host;
    if (on)
        map_del(&app.prof.set.unblocked, site);
    else
        map_set(&app.prof.set.unblocked, site, (void*)1);
    profile_save_settings(&app.prof);
    block_rules_changed();
}

/**
 * Have Back and Forward load anew in all windows: the documents that rest were loaded by the old
 * rules.
 * @return (void)
 */
void block_rules_changed(void) {
    EACH_APP(a) {
        if (a->b)
            browser_drop_resting(a->b);
    }
}

const char block_boxes[] = "##.adsbygoogle\n##[id^=\"div-gpt-ad\"]\n##[id^=\"google_ads_\"]\n"
                           "##[id^=\"taboola-\"]\n##[id^=\"outbrain_\"]\n##.OUTBRAIN\n"
                           "##.trc_related_container\n##[data-concert^=\"leaderboard\"]\n"
                           "##.ad-slot\n##.ad-slot-header__wrapper\n##.ad-slot-container\n"
                           "##.top-banner-ad-container\n##.ad-container\n##.ad-banner\n"
                           "##.ad-wrapper\n##.ad-placeholder\n##.ad-unit\n##.m-ad\n##.dfp-ad\n"
                           "##.advertisement\n##[data-testid^=\"StandardAd\"]\n"
                           "##[data-component^=\"ad-slot\"]\n##[aria-label^=\"Advertisement\"]\n";

#define PLAYER_MEMBERS                                                                             \
    "adPlacements|adSlots|playerAds|adBreakHeartbeatParams|entries[].adClientParams.isAd"
#define PLAYER_PAGES                                                                               \
    "$document,subdocument,cut=var:ytInitialPlayerResponse|var:"                                   \
    "ytInitialReelWatchSequenceResponse|"
#define PLAYER_SITES "youtube.com,youtube-nocookie.com,youtubekids.com"
const char block_players[] =
    "||youtube.com/youtubei/$xhr,cut=" PLAYER_MEMBERS "\n"
    "||youtube-nocookie.com/youtubei/$xhr,cut=" PLAYER_MEMBERS "\n"
    "||youtubekids.com/youtubei/$xhr,cut=" PLAYER_MEMBERS "\n"
    "||youtubei.googleapis.com/youtubei/$xhr,cut=" PLAYER_MEMBERS "\n"
    "||youtube.com/playlist?$xhr,cut=" PLAYER_MEMBERS "\n"
    "||youtube.com/watch?$xhr,cut=" PLAYER_MEMBERS "\n"
    "||youtube.com^" PLAYER_PAGES PLAYER_MEMBERS "\n"
    "||youtube-nocookie.com^" PLAYER_PAGES PLAYER_MEMBERS "\n"
    "||youtubekids.com^" PLAYER_PAGES PLAYER_MEMBERS "\n" PLAYER_SITES
    "##+js(adjust-setTimeout, , 17000, .01)\n" PLAYER_SITES "##ytd-ad-slot-renderer\n" PLAYER_SITES
    "##ytm-companion-slot\n" PLAYER_SITES "##ytd-companion-slot-renderer\n" PLAYER_SITES
    "###player-ads\n" PLAYER_SITES "##ytd-in-feed-ad-layout-renderer\n" PLAYER_SITES
    "##ytd-promoted-sparkles-web-renderer\n" PLAYER_SITES
    "##ytd-player-legacy-desktop-watch-ads-renderer\n" PLAYER_SITES "###masthead-ad\n" PLAYER_SITES
    "##[target-id=\"engagement-panel-ads\"]\n" PLAYER_SITES
    "##ytd-rich-item-renderer:has(> #content > ytd-ad-slot-renderer)\n" PLAYER_SITES
    "##ytm-rich-item-renderer:has(> ad-slot-renderer)\n";

/**
 * Begin to count anew when the tab has got another document, or go on where it was left when Back
 * or Forward shows it again.
 * @param t (Tab*)
 * @return (void)
 */
void block_document(Tab* t) {
    Page* p     = tab_web_page(t);
    const u32 d = p ? page_document_id(p) : 0;
    if (d == t->counted)
        return;
    BlockedLog* left = &t->left[t->nleft++ % ARRAY_LEN(t->left)];
    free(left->refused);
    *left      = (BlockedLog){.doc = t->counted, .n = t->blocked, .refused = t->refused};
    t->counted = d;
    t->blocked = 0;
    t->refused = NULL;
    for (size_t i = 0; i < ARRAY_LEN(t->left) && d; i++)
        if (t->left[i].doc == d) {
            t->blocked = t->left[i].n;
            t->refused = t->left[i].refused;
            t->left[i] = (BlockedLog){0};
            break;
        }
}

/**
 * Free what a tab remembers of refused requests.
 * @param t (Tab*)
 * @return (void)
 */
void block_free(Tab* t) {
    free(t->refused);
    for (size_t i = 0; i < ARRAY_LEN(t->left); i++)
        free(t->left[i].refused);
}

/**
 * Count a request that was refused on a page, and remember its host, in place of the one with the
 * fewest when there is no room.
 * @param t (Tab*)
 * @param url (Str)
 * @return (void)
 */
void block_note(Tab* t, Str url) {
    Str host = url_host_of(url);
    block_document(t);
    if (!t->refused)
        t->refused = xcalloc(BLOCKED_HOSTS, sizeof *t->refused);
    if (!t->blocked++)
        memset(t->refused, 0, BLOCKED_HOSTS * sizeof *t->refused);
    BlockedHost e = {.n = 1};
    host          = str_sub(host, host.n - MIN(host.n, sizeof e.host - 1), host.n);
    memcpy(e.host, host.p, host.n);
    size_t at = 0, least = 0;
    for (; at < BLOCKED_HOSTS && t->refused[at].n && strcmp(t->refused[at].host, e.host); at++)
        if (t->refused[at].n <= t->refused[least].n)
            least = at;
    if (at == BLOCKED_HOSTS)
        at = least;
    else
        e.n += t->refused[at].n;
    memmove(t->refused + 1, t->refused, at * sizeof e);
    t->refused[0] = e;
}

/**
 * Tell what was refused on the page of a tab since it began to load.
 * @param t (const Tab*)
 * @param last (const BlockedHost**) the hosts of the last refused requests, latest first; may be
 * NULL
 * @param nlast (int*) at most BLOCKED_HOSTS; may be NULL
 * @return (int) the number of refused requests
 */
int block_count(const Tab* t, const BlockedHost** last, int* nlast) {
    int n = 0;
    while (t->blocked && t->refused && n < BLOCKED_HOSTS && t->refused[n].n)
        n++;
    if (last)
        *last = t->refused;
    if (nlast)
        *nlast = n;
    return t->blocked;
}

/**
 * Tell whether filter lists had requests of a page refused, not only the short list that is always
 * there.
 * @param t (const Tab*)
 * @return (bool)
 */
bool block_by_lists(const Tab* t) {
    const BlockedHost* all;
    int n;
    block_count(t, &all, &n);
    while (n > 0)
        if (!named(str_c(all[--n].host)))
            return true;
    return false;
}
