#include "dom.h"
static const char* const names[] = {NULL,
#define X(t) #t,
                                    DOM_TAGS(X) DOM_ATTRS(X)
#undef X
#define X(t, s) s,
                                        DOM_ATTRS_ODD(X)
#undef X
};

/**
 * Intern the T_* and A_* names in list order, once; panic when an atom gets another number.
 * @return (void)
 */
__attribute__((constructor(101))) void dom_init(void) {
    static bool done;
    if (done)
        return;
    done = true;
    for (u32 i = 1; i < ARRAY_LEN(names); i++)
        if (atom(str_c(names[i])) != i)
            panic("dom atom table out of order at %s", names[i]);
}
