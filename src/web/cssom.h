#ifndef WEB_CSSOM_H
#define WEB_CSSOM_H
#include "internal.h"

typedef enum { SD_INLINE, SD_COMPUTED, SD_RULE } StyleDeclKind;

typedef struct StyleDecl {
    WebObj o;
    u8 kind;
    bool nothing;
    Atom picture;
    int pseudo;
    JSValue owner;
    Rule* rule;
    Decls* own;
    Str own_src;
    Arena a;
    ComputedStyle* names_of;
    Str* names;
    u32 nnames;
} StyleDecl;

JSValue web_rule_style(Web* w, JSValue rule_obj, Rule* r, WebIfaceId id);
void web_style_protos(Web* w, WebIfaceId id, JSValue proto);
void web_sheet_touched(Web* w, Sheet* s);
JSValue web_sheet_js(Web* w, Sheet* s, JSValue owner_node, JSValue owner_rule);
JSValue web_rule_js(JSValue sheet_obj, Rule* r);
bool web_media_env(Web* w, MediaEnv* env);
int web_parse_pseudo(Str s, bool* unknown);
Str web_pseudo_name(int pseudo);
StyleEngine* web_style_engine(Element* e, Web** w);
#endif
