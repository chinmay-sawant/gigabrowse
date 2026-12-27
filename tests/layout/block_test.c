#include "page.h"

#define Q "<!DOCTYPE html><style>body{margin:0;font:20px/20px Ahem}</style>"
#define AT __FILE__, __LINE__

typedef struct Want {
    const char* id;
    f32 x, y, w, h;
} Want;

typedef struct Case {
    const char* file;
    int line;
    const char* html;
    Want want[8];
} Case;

static const Case cases[] = {
#include "block_cases.h"
#include "inline_cases.h"
#include "position_cases.h"
};

/**
 * Compare the boxes of each case with border boxes computed by hand; DUMP=1 prints trees.
 * @return (int)
 */
int main(void) {
    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        const Case* c = &cases[i];
        Page* p       = page_html(c->html);
        bool bad      = false;
        for (int k = 0; k < 8 && c->want[k].id; k++) {
            const Want* w = &c->want[k];
            Element* e    = page_id(p, w->id);
            Box* b        = e ? box_of(&e->n) : NULL;
            Rect r        = b ? box_page_rect(b, false) : (Rect){-1, -1, -1, -1};
            bool ok       = b && fabsf(r.x - w->x) < .02f && fabsf(r.y - w->y) < .02f &&
                      fabsf(r.w - w->w) < .02f && fabsf(r.h - w->h) < .02f;
            if (ok) {
                t_pass_++;
                continue;
            }
            t_fail_++;
            bad = true;
            fprintf(stderr, "FAIL %s:%d: #%s got %g,%g %gx%g want %g,%g %gx%g\n", c->file, c->line,
                    w->id, r.x, r.y, r.w, r.h, w->x, w->y, w->w, w->h);
        }
        if (bad && getenv("DUMP")) {
            Buf o = {0};
            layout_dump(p->l, &o);
            fprintf(stderr, "%s\n" STR_FMT, c->html, STR_ARG(buf_str(&o)));
            buf_free(&o);
        }
        page_free(p);
    }
    TEST_DONE();
}
