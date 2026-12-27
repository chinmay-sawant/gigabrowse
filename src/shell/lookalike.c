#include "danger.h"
#include "popular.h"
#include "unicode.h"
#include <pthread.h>

enum { LABEL_MAX = 63, ONE_OFF_MIN = 6 };

/* clang-format off */
static const char* const known[] = {
    "google.com", "gmail.com", "youtube.com", "microsoft.com", "outlook.com", "hotmail.com",
    "office365.com", "microsoftonline.com", "onedrive.com", "sharepoint.com", "apple.com", "icloud.com",
    "yahoo.com", "protonmail.com", "tutanota.com", "fastmail.com", "dropbox.com", "docusign.com",
    "adobe.com", "zoom.us", "webex.com", "cloudflare.com", "godaddy.com", "namecheap.com",
    "wetransfer.com", "atlassian.com", "bitbucket.org", "salesforce.com", "okta.com", "zendesk.com",
    "duckduckgo.com", "wikipedia.org", "wordpress.com", "squarespace.com", "mailchimp.com", "gmx.net",
    "web.de",
    "github.com", "gitlab.com", "npmjs.com", "stackoverflow.com", "slack.com", "figma.com",
    "chatgpt.com", "anthropic.com", "mozilla.org", "digitalocean.com", "lastpass.com", "1password.com",
    "bitwarden.com", "dashlane.com",
    "facebook.com", "instagram.com", "whatsapp.com", "messenger.com", "twitter.com", "linkedin.com",
    "telegram.org", "discord.com", "discordapp.com", "snapchat.com", "tiktok.com", "pinterest.com",
    "tumblr.com", "skype.com", "onlyfans.com",
    "amazon.com", "ebay.com", "walmart.com", "bestbuy.com", "etsy.com", "aliexpress.com", "alibaba.com",
    "mercadolibre.com", "rakuten.com", "shopify.com", "zalando.com", "allegro.pl", "flipkart.com",
    "airbnb.com", "expedia.com", "tripadvisor.com", "ryanair.com", "lufthansa.com", "fedex.com",
    "usps.com", "royalmail.com", "craigslist.org", "homedepot.com", "sephora.com", "leboncoin.fr",
    "steampowered.com", "steamcommunity.com", "epicgames.com", "roblox.com", "minecraft.net",
    "playstation.com", "nintendo.com", "blizzard.com", "netflix.com", "spotify.com", "disneyplus.com",
    "primevideo.com",
    "paypal.com", "venmo.com", "wise.com", "squareup.com", "westernunion.com", "moneygram.com",
    "payoneer.com", "chase.com", "bankofamerica.com", "wellsfargo.com", "citibank.com",
    "capitalone.com", "americanexpress.com", "fidelity.com", "vanguard.com", "robinhood.com",
    "barclays.co.uk", "natwest.com", "santander.com", "lloydsbank.com", "halifax.co.uk", "monzo.com",
    "deutsche-bank.de", "commerzbank.de", "sparkasse.de", "postbank.de", "comdirect.de",
    "creditagricole.fr", "labanquepostale.fr", "societegenerale.fr", "bnpparibas.com", "boursorama.com",
    "caixabank.es", "unicredit.it", "intesasanpaolo.com", "raiffeisen.ch", "postfinance.ch",
    "abnamro.nl", "rabobank.nl", "swedbank.se", "danskebank.dk", "scotiabank.com", "desjardins.com",
    "westpac.com.au", "hdfcbank.com", "icicibank.com", "bradesco.com.br", "sberbank.ru",
    "mastercard.com",
    "coinbase.com", "binance.com", "metamask.io", "blockchain.com", "bitfinex.com", "bitstamp.net",
    "kucoin.com", "bybit.com", "opensea.io", "uniswap.org", "pancakeswap.finance", "phantom.app",
    "ledger.com", "trezor.io", "trustwallet.com", "etherscan.io", "coinmarketcap.com",
};

static const char* const plain_words[] = {
    "bankinter.com", "booking.com", "claude.ai", "commbank.com.au", "costco.com", "crypto.com",
    "discover.com", "docker.com", "easyjet.com", "gemini.com", "heroku.com", "klarna.com",
    "kraken.com", "nationwide.co.uk", "netlify.com", "nordea.com", "notion.so", "nubank.com.br",
    "office.com", "openai.com", "proton.me", "reddit.com", "revolut.com", "schwab.com",
    "signal.org", "skrill.com", "stripe.com", "target.com", "tinder.com", "twitch.tv", "usbank.com",
    "vercel.com", "vinted.com", "windows.com",
};

static const char* const innocent[] = {
    "1cloud", "airbnbs", "alegro", "allegra", "allegros", "amazona", "amazone", "amazons",
    "barclay", "bestbus", "betstamp", "bfinance", "bitkinex", "blizzards", "blockchains",
    "blockchair", "botbucket", "camdirect", "capitaline", "citicbank", "credit-agricole",
    "deutschebank", "discard", "discoid", "discords", "doc2sign", "docsign", "enpedia", "exmedia",
    "experia", "fastnail", "giftlab", "gitlawb", "goggle", "goggles", "googly", "hostmail",
    "imcloud", "incloud", "iqloud", "itcloud", "ixcloud", "kiama", "leder", "ledge", "ledged",
    "ledgers", "ledges", "leger", "lodger", "medsenger", "messengers", "mindcraft", "minocraft",
    "nestflix", "openseas", "opensec", "openseo", "outlooks", "papal", "paystation", "phantoms",
    "photon", "playoneer", "postrank", "potbank", "praystation", "robinwood", "robloh", "robox",
    "sber-bank", "shipify", "sophora", "sportify", "spotifyd", "squaredup", "telegraf", "telegrams",
    "teleguam", "tiktokv", "tiktokw", "titter", "tremor", "tresor", "trevor", "tumble", "tumbler",
    "twilter", "twinter", "twister", "twitters", "vanguards", "wallart", "westpa", "westrac",
    "wikimedia", "worldpress",
};

static const struct { u16 cp; char as; } alike[] = {
    {0x00DF, 'b'}, {0x00F0, 'd'}, {0x00F8, 'o'}, {0x00FE, 'p'}, {0x0111, 'd'}, {0x0127, 'h'}, {0x0131, 'l'},
    {0x0138, 'k'}, {0x0142, 'l'}, {0x014B, 'n'}, {0x0167, 't'}, {0x0180, 'b'}, {0x0185, 'b'}, {0x0188, 'c'},
    {0x018C, 'd'}, {0x0192, 'f'}, {0x0199, 'k'}, {0x019A, 'l'}, {0x019E, 'n'}, {0x01A5, 'p'}, {0x01AD, 't'},
    {0x01B4, 'y'}, {0x01B6, 'z'}, {0x01BF, 'p'}, {0x0225, 'z'}, {0x0237, 'j'}, {0x0247, 'e'}, {0x0249, 'j'},
    {0x024B, 'q'}, {0x024D, 'r'}, {0x024F, 'y'}, {0x0251, 'a'}, {0x0253, 'b'}, {0x0256, 'd'}, {0x0257, 'd'},
    {0x0260, 'g'}, {0x0261, 'g'}, {0x0262, 'g'}, {0x0266, 'h'}, {0x0268, 'l'}, {0x0269, 'l'}, {0x026A, 'l'},
    {0x026B, 'l'}, {0x026F, 'w'}, {0x0271, 'm'}, {0x0272, 'n'}, {0x0273, 'n'}, {0x0274, 'n'}, {0x0275, 'o'},
    {0x027C, 'r'}, {0x027D, 'r'}, {0x027E, 'r'}, {0x0280, 'r'}, {0x0282, 's'}, {0x0288, 't'}, {0x0289, 'u'},
    {0x028B, 'v'}, {0x028F, 'y'}, {0x0290, 'z'}, {0x0299, 'b'}, {0x029C, 'h'}, {0x029D, 'j'}, {0x029F, 'l'},
    {0x03B1, 'a'}, {0x03B2, 'b'}, {0x03B3, 'y'}, {0x03B5, 'e'}, {0x03B7, 'n'}, {0x03B9, 'l'}, {0x03BA, 'k'},
    {0x03BD, 'v'}, {0x03BF, 'o'}, {0x03C1, 'p'}, {0x03C3, 'o'}, {0x03C4, 't'}, {0x03C5, 'u'}, {0x03C7, 'x'},
    {0x03C9, 'w'}, {0x03DD, 'f'}, {0x03F2, 'c'}, {0x03F3, 'j'},
    {0x0430, 'a'}, {0x0432, 'b'}, {0x0433, 'r'}, {0x0435, 'e'}, {0x043A, 'k'}, {0x043C, 'm'}, {0x043D, 'h'},
    {0x043E, 'o'}, {0x043F, 'n'}, {0x0440, 'p'}, {0x0441, 'c'}, {0x0442, 't'}, {0x0443, 'y'}, {0x0445, 'x'},
    {0x0448, 'w'}, {0x044C, 'b'}, {0x0455, 's'}, {0x0456, 'l'}, {0x0458, 'j'}, {0x0461, 'w'}, {0x0475, 'v'},
    {0x0491, 'r'}, {0x049B, 'k'}, {0x04AF, 'y'}, {0x04B3, 'x'}, {0x04BB, 'h'}, {0x04BD, 'e'}, {0x04CF, 'l'},
    {0x04D5, 'e'}, {0x04E9, 'o'}, {0x0501, 'd'}, {0x050D, 'g'}, {0x051B, 'q'}, {0x051D, 'w'},
    {0x0561, 'w'}, {0x0563, 'q'}, {0x0566, 'q'}, {0x0570, 'h'}, {0x0575, 'j'}, {0x0578, 'n'}, {0x057D, 'u'},
    {0x0581, 'g'}, {0x0582, 'l'}, {0x0584, 'p'}, {0x0585, 'o'},
    {0x1D00, 'a'}, {0x1D04, 'c'}, {0x1D05, 'd'}, {0x1D07, 'e'}, {0x1D0A, 'j'}, {0x1D0B, 'k'}, {0x1D0D, 'm'},
    {0x1D0F, 'o'}, {0x1D18, 'p'}, {0x1D1B, 't'}, {0x1D1C, 'u'}, {0x1D20, 'v'}, {0x1D21, 'w'}, {0x1D22, 'z'},
    {0x2C73, 'w'}, {0xA730, 'f'}, {0xA731, 's'},
};

/* clang-format on */

typedef struct Look {
    char plain[LABEL_MAX + 1], shape[LABEL_MAX + 1];
    size_t n;
    bool foreign;
} Look;

#define KNOWN (ARRAY_LEN(known) + ARRAY_LEN(plain_words))

static Look looks[KNOWN];
static pthread_once_t once = PTHREAD_ONCE_INIT;

/**
 * Return the Latin letter that a character looks like, or 0.
 * @param cp (u32)
 * @return (char)
 */
static char latin(u32 cp) {
    u32 parts[4];
    if (cp < 0x80)
        return (char)cp;
    for (size_t i = 0; i < ARRAY_LEN(alike); i++)
        if (alike[i].cp == cp)
            return alike[i].as;
    for (int depth = 0; depth < 4 && uc_decompose(cp, parts) > 1; depth++)
        cp = parts[0];
    if (cp < 0x80)
        return (char)cp;
    for (size_t i = 0; i < ARRAY_LEN(alike); i++)
        if (alike[i].cp == cp)
            return alike[i].as;
    return 0;
}

/**
 * Write how a name looks: 1 as l, 0 as o, rn as m and so on.
 * @param l (Look*) with plain
 * @return (void)
 */
static void set_shape(Look* l) {
    size_t n = 0;
    for (size_t i = 0; i < l->n; i++) {
        char c = l->plain[i], next = i + 1 < l->n ? l->plain[i + 1] : 0;
        if ((c == 'r' && next == 'n') || (c == 'v' && next == 'v')) {
            l->shape[n++] = c == 'r' ? 'm' : 'w';
            i++;
        } else
            l->shape[n++] = c == '0' ? 'o' : c == '1' || c == 'i' ? 'l' : c == '5' ? 's' : c;
    }
    l->shape[n] = 0;
}

/**
 * Take a name apart.
 * @param label (Str) UTF-8, lower case
 * @param l (Look*)
 * @return (bool) false when it has letters that look like none of a to z
 */
static bool look(Str label, Look* l) {
    *l = (Look){0};
    for (const char *p = label.p, *end = label.p + label.n; p < end;) {
        u32 cp = utf8_next(&p, end);
        char c = latin(cp);
        l->foreign |= cp >= 0x80;
        if (uc_is_combining(cp))
            continue;
        if (!c || l->n == LABEL_MAX)
            return false;
        l->plain[l->n++] = c;
    }
    set_shape(l);
    return true;
}

/**
 * Return the domain of a known site, the plain words coming last.
 * @param i (size_t) below KNOWN
 * @return (const char*)
 */
static const char* site_at(size_t i) {
    return i < ARRAY_LEN(known) ? known[i] : plain_words[i - ARRAY_LEN(known)];
}

/**
 * Return the part of a domain before its first dot.
 * @param domain (Str)
 * @return (Str)
 */
static Str first_label(Str domain) {
    ptrdiff_t dot = str_find_ch(domain, '.');
    return dot < 0 ? domain : str_sub(domain, 0, (size_t)dot);
}

/**
 * Take the known names apart.
 * @return (void)
 */
static void prepare(void) {
    for (size_t i = 0; i < KNOWN; i++)
        look(first_label(str_c(site_at(i))), &looks[i]);
}

/**
 * Tell whether one letter more, less or other, or two in the wrong order, make b of a.
 * @param a (const Look*)
 * @param b (const Look*) another name
 * @return (bool)
 */
static bool one_off(const Look* a, const Look* b) {
    if (a->n > b->n + 1 || b->n > a->n + 1)
        return false;
    const char *x = a->plain, *y = b->plain;
    if (*x != *y)
        return false;
    while (*x && *x == *y)
        x++, y++;
    if (a->n != b->n)
        return a->n > b->n ? !strcmp(x + 1, y) : !strcmp(x, y + 1);
    return !strcmp(x + 1, y + 1) || (x[1] && x[0] == y[1] && x[1] == y[0] && !strcmp(x + 2, y + 2));
}

/**
 * Tell whether a domain is one of the well-known ones.
 * @param registrable (Str)
 * @return (bool)
 */
bool known_site(Str registrable) {
    for (size_t i = 0; i < KNOWN; i++)
        if (str_eq(registrable, str_c(site_at(i))))
            return true;
    return false;
}

/**
 * Tell whether a name is a word or a company of its own.
 * @param label (Str)
 * @return (bool)
 */
static bool is_innocent(Str label) {
    for (size_t i = 0; i < ARRAY_LEN(innocent); i++)
        if (str_eq(label, str_c(innocent[i])))
            return true;
    for (size_t i = 0; i < KNOWN; i++)
        if (str_eq(label, first_label(str_c(site_at(i)))))
            return true;
    return false;
}

/**
 * Find the well-known site that a host was made to be taken for.
 * @param host (Str) as in a URL: ASCII, lower case
 * @return (const char*) its domain, or NULL
 */
const char* lookalike(Str host) {
    Str site = psl_registrable_domain(host), label = first_label(site);
    if (!label.n || is_innocent(label) || popular(site))
        return NULL;
    Buf shown = {0};
    Look l;
    if (str_starts(label, S("xn--")))
        idna_to_unicode(label, &shown);
    else
        buf_puts(&shown, label);
    bool ok = look(buf_str(&shown), &l);
    buf_free(&shown);
    if (!ok)
        return NULL;
    pthread_once(&once, prepare);
    for (size_t i = 0; i < KNOWN; i++)
        if (!strcmp(l.shape, looks[i].shape))
            return site_at(i);
    for (size_t i = 0; i < ARRAY_LEN(known); i++)
        if (looks[i].n >= ONE_OFF_MIN && one_off(&looks[i], &l))
            return site_at(i);
    return NULL;
}
