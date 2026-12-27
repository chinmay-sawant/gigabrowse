#include "shell.h"
#include "objc.h"

/**
 * Copy a string of CoreFoundation, or an empty one when it does not fit.
 * @param s (CFStringRef) or NULL
 * @param out (char*)
 * @param cap (size_t)
 * @return (bool)
 */
static bool copy(CFStringRef s, char* out, size_t cap) {
    const bool ok = s && CFStringGetCString(s, out, (CFIndex)cap, kCFStringEncodingUTF8);
    if (!ok)
        *out = 0;
    return ok;
}

/**
 * Copy the name of a country in a language.
 * @param code (CFStringRef)
 * @param lang (CFLocaleRef)
 * @param out (char*)
 * @param cap (size_t)
 * @return (bool)
 */
static bool country(CFStringRef code, CFLocaleRef lang, char* out, size_t cap) {
    CFStringRef s = CFLocaleCopyDisplayNameForPropertyValue(lang, kCFLocaleCountryCode, code);
    const bool ok = copy(s, out, cap);
    if (s)
        CFRelease(s);
    return ok;
}

/**
 * Append the English name of a country.
 * @param code (Str) two letters
 * @param out (Buf*)
 * @return (bool) false when there is no such country
 */
bool habits_country_name(Str code, Buf* out) {
    char name[120];
    if (code.n != 2 || !ch_alpha((u8)code.p[0]) || !ch_alpha((u8)code.p[1]))
        return false;
    CFStringRef c  = CFStringCreateWithBytes(NULL, (const u8*)code.p, 2, kCFStringEncodingASCII, 0);
    CFLocaleRef en = CFLocaleCreate(NULL, CFSTR("en"));
    const bool ok  = country(c, en, name, sizeof name) && !str_ieq(str_c(name), code);
    if (ok)
        buf_puts(out, str_c(name));
    CFRelease(en);
    CFRelease(c);
    return ok;
}

/**
 * Find a country by its name in English or in the user's language, or by its two letters.
 * @param name (Str)
 * @param out (char[3])
 * @return (bool)
 */
bool habits_country_code(Str name, char out[3]) {
    CFArrayRef codes  = CFLocaleCopyISOCountryCodes();
    CFLocaleRef in[2] = {CFLocaleCreate(NULL, CFSTR("en")), CFLocaleCopyCurrent()};
    bool found        = false;
    name              = str_trim(name);
    for (CFIndex i = 0; i < CFArrayGetCount(codes) && !found && name.n; i++) {
        CFStringRef c = CFArrayGetValueAtIndex(codes, i);
        char own[120];
        found = copy(c, out, 3) && str_ieq(name, str_c(out));
        for (int k = 0; k < 2 && !found && *out; k++)
            found = country(c, in[k], own, sizeof own) && str_ieq(name, str_c(own));
    }
    CFRelease(in[0]);
    CFRelease(in[1]);
    CFRelease(codes);
    return found;
}
