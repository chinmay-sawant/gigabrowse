#include "phonelink.h"
#include "json.h"
#include "message.h"
#include "http.h"
#include "os.h"

enum { VALUES_MAX = 4000, FROM_MOST = 60 };

#define TYPE "kdeconnect."
#define STEP_TYPE "gigabrowse.pair"

/**
 * Tell whether an id has the form that all devices give theirs.
 * @param id (Str)
 * @return (bool)
 */
bool phone_id_ok(Str id) {
    if (id.n < PHONE_ID_LEAST || id.n > PHONE_ID_MOST)
        return false;
    for (size_t i = 0; i < id.n; i++)
        if (!ch_alpha(id.p[i]) && !ch_digit(id.p[i]) && id.p[i] != '_' && id.p[i] != '-')
            return false;
    return true;
}

/**
 * Tell whether a character is seen as itself: none that controls, joins or turns a text around.
 * @param cp (u32)
 * @return (bool)
 */
static bool plain(u32 cp) {
    return cp >= 0x20 && !(cp >= 0x7F && cp < 0xA0) && !(cp >= 0x200B && cp <= 0x200F) &&
           !(cp >= 0x2028 && cp <= 0x202E) && !(cp >= 0x2060 && cp <= 0x206F) && cp != 0xFEFF &&
           !(cp >= 0xD800 && cp < 0xE000);
}

/**
 * Copy a short text for one line: a name, or who sent something.
 * @param s (Str)
 * @param but (const char*) characters to leave out
 * @param most (int) characters
 * @param out (Buf*)
 * @return (void)
 */
static void put_short(Str s, const char* but, int most, Buf* out) {
    const char *p = s.p, *end = s.p + s.n;
    while (p < end && most > 0) {
        const u32 cp = utf8_next(&p, end);
        if (!plain(cp) || (cp < 0x80 && strchr(but, (int)cp)) || (cp == ' ' && !out->n))
            continue;
        buf_put_cp(out, cp);
        most--;
    }
    while (out->n && out->p[out->n - 1] == ' ')
        out->n--;
}

/**
 * Append a name without what the protocol forbids in one.
 * @param name (Str)
 * @param out (Buf*) empty
 * @return (void)
 */
void phone_name_clean(Str name, Buf* out) { put_short(name, "\"',;:.!?()[]<>", 32, out); }

/**
 * Copy a text of several lines into the arena, as sound UTF-8 without control characters.
 * @param a (Arena*)
 * @param s (Str)
 * @return (Str)
 */
static Str text_clean(Arena* a, Str s) {
    Buf b = {0};
    for (const char *p = s.p, *end = s.p + s.n; p < end;) {
        const u32 cp = utf8_next(&p, end);
        if (cp == '\n' || cp == '\t' ||
            (cp >= 0x20 && cp != 0x7F && !(cp >= 0xD800 && cp < 0xE000)))
            buf_put_cp(&b, cp);
    }
    const Str out = arena_str(a, buf_str(&b));
    buf_free(&b);
    return out;
}

/**
 * Read a whole number that some devices write as a string.
 * @param o (const Json*)
 * @param key (const char*)
 * @param most (f64)
 * @return (u64) 0 when there is none, or it is out of range
 */
static u64 whole(const Json* o, const char* key, f64 most) {
    const Str s = json_text(o, key);
    f64 v       = json_num(o, key, 0);
    if (s.n && s.n < 16) {
        v = 0;
        for (size_t i = 0; i < s.n; i++)
            v = ch_digit(s.p[i]) ? v * 10 + (s.p[i] - '0') : -1e18;
    }
    return v >= 1 && v <= most ? (u64)v : 0;
}

/**
 * Read who a device says to be.
 * @param a (Arena*)
 * @param body (const Json*)
 * @param out (PhonePacket*)
 * @return (void)
 */
static void read_identity(Arena* a, const Json* body, PhonePacket* out) {
    Buf name = {0};
    phone_name_clean(json_text(body, "deviceName"), &name);
    out->kind           = PACKET_IDENTITY;
    out->id             = json_text(body, "deviceId");
    out->name           = arena_str(a, buf_str(&name));
    out->target         = json_text(body, "targetDeviceId");
    out->version        = (int)whole(body, "protocolVersion", 1000);
    out->target_version = (int)whole(body, "targetProtocolVersion", 1000);
    out->port           = (int)whole(body, "tcpPort", 65535);
    out->ours           = whole(body, "gigabrowsePairing", 1000) > 0;
    buf_free(&name);
}

/**
 * Read a step of pairing between two of our own browsers.
 * @param body (const Json*)
 * @param out (PhonePacket*)
 * @return (bool) false: this is none
 */
static bool read_step(const Json* body, PhonePacket* out) {
    const Str hex = json_text(body, "proof");
    out->kind     = PACKET_STEP;
    out->step     = (PhoneStep)whole(body, "step", STEP__N - 1);
    return out->step == STEP_YES ? !hex.n : out->step && hex_read(hex, out->proof, PHONE_PROOF_N);
}

/**
 * Look for the code and the link in a text.
 * @param a (Arena*)
 * @param text (Str)
 * @param called (bool) only a code that the text calls one
 * @param out (PhonePacket*)
 * @return (void)
 */
static void look_into(Arena* a, Str text, bool called, PhonePacket* out) {
    MessageCode m;
    Str link;
    if (message_code(text, &m) && (m.called || !called)) {
        out->code  = arena_str(a, str_c(m.code));
        out->host  = arena_str(a, str_c(m.host));
        out->frame = arena_str(a, str_c(m.frame));
    }
    if (message_link(text, &link) && link.n <= PHONE_URL)
        out->link = arena_str(a, link);
    memset(&m, 0, sizeof m);
}

/**
 * Take a text that the user has sent.
 * @param a (Arena*)
 * @param s (Str)
 * @param gift (PhoneGift)
 * @param out (PhonePacket*)
 * @return (void)
 */
static void take_text(Arena* a, Str s, PhoneGift gift, PhonePacket* out) {
    out->gift = s.n > PHONE_TEXT ? GIFT_LARGE : gift;
    if (out->gift == GIFT_LARGE)
        return;
    const Str clean = text_clean(a, s);
    if (clean.n > PHONE_TEXT) {
        out->gift = GIFT_LARGE;
        return;
    }
    out->text = clean;
    out->kind = str_trim(out->text).n ? PACKET_GIFT : PACKET_OTHER;
    look_into(a, out->text, false, out);
}

/**
 * Tell whether an address is one of the web, and write it as we do.
 * @param a (Arena*)
 * @param s (Str)
 * @param out (Str*)
 * @return (bool)
 */
static bool web_address(Arena* a, Str s, Str* out) {
    Url u = {0};
    const bool ok =
        s.n <= PHONE_URL && url_parse(s, NULL, &u) && url_is_http(&u) && u.href.n <= PHONE_URL;
    if (ok)
        *out = arena_str(a, u.href);
    url_free(&u);
    return ok;
}

/**
 * Read a page, a text or a file that was shared.
 * @param a (Arena*)
 * @param packet (const Json*)
 * @param body (const Json*)
 * @param out (PhonePacket*)
 * @return (void)
 */
static void read_share(Arena* a, const Json* packet, const Json* body, PhonePacket* out) {
    const Str url = json_text(body, "url"), text = json_text(body, "text");
    out->kind = PACKET_GIFT;
    if (json_get(body, "filename") || json_get(packet, "payloadSize"))
        out->gift = GIFT_FILE;
    else if (text.n)
        take_text(a, text, GIFT_TEXT, out);
    else if (web_address(a, url, &out->text))
        out->gift = GIFT_PAGE;
    else
        out->kind = PACKET_OTHER;
}

/**
 * Take only the code or the link out of a notification, and who sent it.
 * @param a (Arena*)
 * @param body (const Json*)
 * @param out (PhonePacket*)
 * @return (void)
 */
static void read_note(Arena* a, const Json* body, PhonePacket* out) {
    const Str title = json_text(body, "title"), app = json_text(body, "appName");
    Str text = json_text(body, "text");
    Buf from = {0};
    if (json_true(body, "isCancel"))
        return;
    if (!text.n)
        text = json_text(body, "ticker");
    if (text.n > PHONE_TEXT)
        return;
    out->gift = GIFT_NOTE;
    look_into(a, text_clean(a, text), true, out);
    if (!out->code.n && !out->link.n)
        return;
    put_short(title.n ? title : app, "", FROM_MOST, &from);
    out->from = arena_str(a, buf_str(&from));
    out->kind = PACKET_GIFT;
    buf_free(&from);
}

/**
 * Read a packet.
 * @param a (Arena*)
 * @param line (Str)
 * @param open (bool) more than identities and pairing is looked at
 * @param out (PhonePacket*)
 * @return (bool) false: this is none
 */
bool phone_packet_read(Arena* a, Str line, bool open, PhonePacket* out) {
    *out               = (PhonePacket){0};
    const Json* packet = json_parse_most(a, line, VALUES_MAX);
    const Json* body   = json_get(packet, "body");
    const Str type     = json_text(packet, "type");
    if (!body || body->type != JSON_OBJECT)
        return false;
    if (str_eq(type, S(STEP_TYPE)))
        return read_step(body, out);
    if (!str_starts(type, S(TYPE)))
        return false;
    const Str is = str_sub(type, sizeof TYPE - 1, type.n);
    if (str_eq(is, S("identity")))
        read_identity(a, body, out);
    else if (str_eq(is, S("pair"))) {
        const Json* pair = json_get(body, "pair");
        if (!pair || pair->type != JSON_BOOL)
            return false;
        out->kind = PACKET_PAIR;
        out->pair = pair->number != 0;
        out->time = whole(body, "timestamp", 1e12);
    } else if (!open)
        return true;
    else if (str_eq(is, S("share.request")))
        read_share(a, packet, body, out);
    else if (str_eq(is, S("clipboard"))) {
        out->kind = PACKET_GIFT;
        take_text(a, json_text(body, "content"), GIFT_CLIP, out);
    } else if (str_eq(is, S("notification")))
        read_note(a, body, out);
    return true;
}

/**
 * Begin a packet, up to the first member of its body.
 * @param out (Buf*)
 * @param type (const char*) all of it
 * @return (void)
 */
static void put_head(Buf* out, const char* type) {
    buf_printf(out, "{\"id\":%.0f,\"type\":\"%s\",\"body\":{", wall_ms(), type);
}

/**
 * Append a member whose value is a string.
 * @param out (Buf*)
 * @param key (const char*)
 * @param s (Str)
 * @return (void)
 */
static void put_member(Buf* out, const char* key, Str s) {
    buf_printf(out, "\"%s\":", key);
    json_quote(out, s);
}

/**
 * Write who this computer is.
 * @param out (Buf*)
 * @param who (const PhoneIdentity*)
 * @return (void)
 */
void phone_put_identity(Buf* out, const PhoneIdentity* who) {
    put_head(out, TYPE "identity");
    put_member(out, "deviceId", who->id);
    buf_putc(out, ',');
    put_member(out, "deviceName", who->name);
    buf_printf(out, ",\"protocolVersion\":%d", PHONE_PROTOCOL);
    if (who->port)
        buf_printf(out, ",\"tcpPort\":%d", who->port);
    if (who->target.n) {
        buf_putc(out, ',');
        put_member(out, "targetDeviceId", who->target);
        buf_printf(out, ",\"targetProtocolVersion\":%d", PHONE_PROTOCOL);
    }
    if (who->whole) {
        buf_puts(out, os_brand.mobile ? S(",\"deviceType\":\"phone\"")
                                      : S(",\"deviceType\":\"desktop\""));
        buf_puts(out, S(",\"incomingCapabilities\":[\"" TYPE "share.request\",\"" TYPE
                        "clipboard\",\"" TYPE "notification\"],\"outgoingCapabilities\":[\"" TYPE
                        "share.request\"],\"gigabrowsePairing\":1"));
    }
    buf_puts(out, S("}}\n"));
}

/**
 * Write that this computer wants to be paired, or not any more.
 * @param out (Buf*)
 * @param on (bool)
 * @param time (u64) of the question; 0: this is the answer
 * @return (void)
 */
void phone_put_pair(Buf* out, bool on, u64 time) {
    put_head(out, TYPE "pair");
    buf_printf(out, "\"pair\":%s", on ? "true" : "false");
    if (time)
        buf_printf(out, ",\"timestamp\":%llu", (unsigned long long)time);
    buf_puts(out, S("}}\n"));
}

/**
 * Write a step of pairing between two of our own browsers.
 * @param out (Buf*)
 * @param step (PhoneStep)
 * @param data (Str) its bytes
 * @return (void)
 */
void phone_put_step(Buf* out, PhoneStep step, Str data) {
    put_head(out, STEP_TYPE);
    buf_printf(out, "\"step\":%d,\"proof\":\"", step);
    hex_put(out, (const u8*)data.p, data.n);
    buf_puts(out, S("\"}}\n"));
}

/**
 * Write a page that is to be opened.
 * @param out (Buf*)
 * @param url (Str)
 * @return (void)
 */
void phone_put_page(Buf* out, Str url) {
    put_head(out, TYPE "share.request");
    put_member(out, "url", url);
    buf_puts(out, S("}}\n"));
}
