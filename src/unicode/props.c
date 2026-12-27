#include "unicode.h"
#include "tables.h"

/**
 * Tell whether cp has a UCF_* property flag.
 * @param cp (u32)
 * @param f (u32)
 * @return (bool)
 */
static bool flag(u32 cp, u32 f) { return uc_char(cp)->flags & f; }

/**
 * Tell whether cp has the property ID_Start.
 * @param cp (u32)
 * @return (bool)
 */
bool uc_id_start(u32 cp) { return flag(cp, UCF_ID_START); }

/**
 * Tell whether cp has the property ID_Continue.
 * @param cp (u32)
 * @return (bool)
 */
bool uc_id_continue(u32 cp) { return flag(cp, UCF_ID_CONTINUE); }

/**
 * Tell whether cp has the property White_Space.
 * @param cp (u32)
 * @return (bool)
 */
bool uc_white_space(u32 cp) { return flag(cp, UCF_WHITE_SPACE); }

/**
 * Tell whether cp is shown as an emoji by default (Emoji_Presentation).
 * @param cp (u32)
 * @return (bool)
 */
bool uc_is_emoji_presentation(u32 cp) { return flag(cp, UCF_EMOJI_PRES); }

/**
 * Tell whether cp has the property Default_Ignorable_Code_Point.
 * @param cp (u32)
 * @return (bool)
 */
bool uc_default_ignorable(u32 cp) { return flag(cp, UCF_DEFAULT_IGNORABLE); }

/**
 * Return nonzero when cp is a wide character in East Asian text.
 * @param cp (u32)
 * @return (int)
 */
int uc_east_asian_wide(u32 cp) { return flag(cp, UCF_WIDE); }

/**
 * Return the Canonical_Combining_Class of cp, 0 for starters.
 * @param cp (u32)
 * @return (int)
 */
int uc_combining_class(u32 cp) { return uc_norm(cp)->ccc; }

/**
 * Return the Arabic Joining_Type of cp as one of the letters U, C, D, R, L and T.
 * @param cp (u32)
 * @return (int)
 */
int uc_joining_type(u32 cp) { return "UCDRLT"[uc_char(cp)->jt]; }

/**
 * Tell whether cp is a mark (general category Mn, Mc or Me).
 * @param cp (u32)
 * @return (bool)
 */
bool uc_is_combining(u32 cp) {
    u8 gc = uc_char(cp)->gc;
    return gc == GC_Mn || gc == GC_Mc || gc == GC_Me;
}

/**
 * Return the script of cp as a four-letter ISO 15924 code packed into a u32.
 * @param cp (u32)
 * @return (u32)
 */
u32 uc_script(u32 cp) { return uc_script_tags[cp > UC_MAX ? 0 : uc_script_get(cp)]; }

/**
 * Return the mirrored counterpart of cp, or cp itself.
 * @param cp (u32)
 * @return (u32)
 */
u32 uc_mirror(u32 cp) {
    size_t lo = 0, hi = ARRAY_LEN(uc_mirror_pairs) / 2;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (uc_mirror_pairs[mid * 2] == cp)
            return uc_mirror_pairs[mid * 2 + 1];
        if (uc_mirror_pairs[mid * 2] < cp)
            lo = mid + 1;
        else
            hi = mid;
    }
    return cp;
}

/**
 * Find a property value by its exact name; its ranges with their number, or NULL.
 * @param t (const UcPropName*)
 * @param n (size_t)
 * @param name (Str)
 * @param npairs (size_t*)
 * @return (const u32*)
 */
static const u32* find(const UcPropName* t, size_t n, Str name, size_t* npairs) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        int c      = str_cmp(str_c(t[mid].name), name);
        if (!c) {
            *npairs = t[mid].npairs;
            return uc_range_pool + t[mid].off;
        }
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

#define FIND(table, name) find(table, ARRAY_LEN(table), name, npairs)

/**
 * Return the static ranges of a \p{...} expression with *npairs, or NULL when unknown.
 * @param expr (Str)
 * @param npairs (size_t*)
 * @return (const u32*)
 */
const u32* uc_property_ranges(Str expr, size_t* npairs) {
    *npairs      = 0;
    ptrdiff_t eq = str_find_ch(expr, '=');
    if (eq < 0) {
        const u32* r = FIND(uc_prop_gc, expr);
        return r ? r : FIND(uc_prop_binary, expr);
    }
    Str key = str_sub(expr, 0, (size_t)eq), val = str_sub(expr, (size_t)eq + 1, expr.n);
    if (str_eq(key, S("General_Category")) || str_eq(key, S("gc")))
        return FIND(uc_prop_gc, val);
    if (str_eq(key, S("Script")) || str_eq(key, S("sc")))
        return FIND(uc_prop_sc, val);
    if (str_eq(key, S("Script_Extensions")) || str_eq(key, S("scx")))
        return FIND(uc_prop_scx, val);
    return NULL;
}
