#include "unicode.h"
#include "tables.h"

/**
 * Look up a property of strings for the v flag; false when unknown. See unicode.h.
 * @param name (Str)
 * @param out (UcStrings*)
 * @return (bool)
 */
bool uc_property_strings(Str name, UcStrings* out) {
    for (size_t i = 0; i < ARRAY_LEN(uc_string_props); i++) {
        const UcStringProp* p = &uc_string_props[i];
        if (!str_eq(str_c(p->name), name))
            continue;
        *out = (UcStrings){uc_string_singles, p->nsingles, uc_string_words + p->words, p->nwords};
        return true;
    }
    return false;
}
