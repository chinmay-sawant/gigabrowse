#ifndef CSS_SYNTAX_H
#define CSS_SYNTAX_H
#include "base.h"

typedef enum {
    TK_EOF,
    TK_WS,
    TK_IDENT,
    TK_FUNC,
    TK_AT,
    TK_HASH,
    TK_STR,
    TK_BADSTR,
    TK_URL,
    TK_BADURL,
    TK_DELIM,
    TK_NUM,
    TK_PCT,
    TK_DIM,
    TK_URANGE,
    TK_CDO,
    TK_CDC,
    TK_COLON,
    TK_SEMI,
    TK_COMMA,
    TK_LBRACK,
    TK_RBRACK,
    TK_LPAREN,
    TK_RPAREN,
    TK_LBRACE,
    TK_RBRACE
} TokType;

enum { TF_WS_BEFORE = 1, TF_INT = 2, TF_ID = 4, TF_EOF = 8, TF_SIGN = 16 };

typedef struct Tok {
    u8 type, flags;
    u16 kw;
    u32 match;
    u32 start, end;
    Str s;
    f64 num;
} Tok;

typedef struct Lex {
    const char *base, *p, *end;
    Arena* arena;
    bool urange;
} Lex;

Lex lex_new(Str src, Arena* arena);
void css_lex_next(Lex* l, Tok* t);

typedef struct Toks {
    Tok* p;
    size_t n, cap;
} Toks;

void toks_collect(Str src, Arena* arena, bool keep_ws, Toks* out);
void toks_link(Toks* t);
u16 kw_id(Str s);

typedef enum { SYN_END, SYN_AT, SYN_RULE, SYN_DECL, SYN_ERROR } SynItem;

typedef struct Syn {
    Lex lex;
    Str name;
    Str prelude;
    Toks value;
    Str value_text;
    bool important, has_block, has_var, bad;
    int depth;
    bool bare;
} Syn;

typedef enum { SYN_TOP, SYN_BLOCK_RULES, SYN_BLOCK_DECLS } SynMode;

Syn syn_new(Str src, Arena* arena);
void syn_free(Syn* s);
SynItem syn_next(Syn* s, SynMode mode);
Str syn_skip_block(Syn* s);

bool css_ident_char(int c);
void css_put_ident(Buf* b, Str s);
void css_put_string(Buf* b, Str s);
void css_put_num(Buf* b, f64 v);
#endif
