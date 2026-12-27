#include "js.h"
#include "os.h"
#include "shell.h"

/**
 * Append the English name of a country.
 * @param code (Str) two letters
 * @param out (Buf*)
 * @return (bool) false when there is no such country
 */
bool habits_country_name(Str code, Buf* out) {
    const Str name = js_region_name(S("en"), code);
    buf_puts(out, name);
    return name.n > 0;
}

/**
 * Find a country by its name in English or in the user's language, or by its two letters.
 * @param name (Str)
 * @param out (char[3])
 * @return (bool)
 */
bool habits_country_code(Str name, char out[3]) {
    char here[64];
    name = str_trim(name);
    os_locale(here, sizeof here);
    const ptrdiff_t more = str_find(str_c(here), S("-u-"));
    const Str lang[2]    = {S("en"), more < 0 ? str_c(here) : str_n(here, (size_t)more)};
    for (int i = 0; name.n && i < 26 * 26; i++) {
        out[0]         = (char)('A' + i / 26);
        out[1]         = (char)('A' + i % 26);
        out[2]         = 0;
        const Str code = str_n(out, 2);
        if (js_region_name(lang[0], code).n &&
            (str_ieq(name, code) || str_ieq(name, js_region_name(lang[0], code)) ||
             str_ieq(name, js_region_name(lang[1], code))))
            return true;
    }
    return false;
}
