#ifndef HTML_TOKENIZER_H
#define HTML_TOKENIZER_H
#include "../dom/dom_int.h"

typedef enum { TK_START, TK_END, TK_COMMENT, TK_PI, TK_DOCTYPE, TK_EOF } TokenType;

typedef struct TokAttr {
    Atom name;
    Str value;
} TokAttr;

typedef struct Token {
    TokenType type;
    Atom tag;
    bool self_closing;
    const TokAttr* attrs;
    size_t nattrs;
    Str data;
    Str name, pub, sys;
    bool force_quirks;
} Token;

typedef enum {
    S_DATA,
    S_RCDATA,
    S_RAWTEXT,
    S_SCRIPT,
    S_PLAINTEXT,
    S_CDATA,
    S_TAG_OPEN,
    S_END_TAG_OPEN,
    S_TAG_NAME,
    S_TEXT_LT,
    S_TEXT_END_OPEN,
    S_TEXT_END_NAME,
    S_SCRIPT_ESC_START,
    S_SCRIPT_ESC_START_DASH,
    S_SCRIPT_ESC,
    S_SCRIPT_ESC_DASH,
    S_SCRIPT_ESC_DASH2,
    S_SCRIPT_ESC_LT,
    S_SCRIPT_DBL_START,
    S_SCRIPT_DBL,
    S_SCRIPT_DBL_DASH,
    S_SCRIPT_DBL_DASH2,
    S_SCRIPT_DBL_LT,
    S_SCRIPT_DBL_END,
    S_BEFORE_ATTR,
    S_ATTR_NAME,
    S_AFTER_ATTR_NAME,
    S_BEFORE_VALUE,
    S_VALUE_DQ,
    S_VALUE_SQ,
    S_VALUE_UNQ,
    S_AFTER_VALUE,
    S_SELF_CLOSING,
    S_BOGUS_COMMENT,
    S_MARKUP_DECL,
    S_COMMENT_START,
    S_COMMENT_START_DASH,
    S_COMMENT,
    S_COMMENT_LT,
    S_COMMENT_LT_BANG,
    S_COMMENT_LT_BANG_DASH,
    S_COMMENT_LT_BANG_DASH2,
    S_COMMENT_END_DASH,
    S_COMMENT_END,
    S_COMMENT_END_BANG,
    S_DOCTYPE,
    S_BEFORE_DOCTYPE_NAME,
    S_DOCTYPE_NAME,
    S_AFTER_DOCTYPE_NAME,
    S_AFTER_PUBLIC_KW,
    S_BEFORE_PUBLIC,
    S_PUBLIC,
    S_AFTER_PUBLIC,
    S_BETWEEN_PUBLIC_SYSTEM,
    S_AFTER_SYSTEM_KW,
    S_BEFORE_SYSTEM,
    S_SYSTEM,
    S_AFTER_SYSTEM,
    S_BOGUS_DOCTYPE,
    S_CDATA_BRACKET,
    S_CDATA_END,
    S_PI_OPEN,
    S_PI_TARGET,
    S_PI_AFTER_TARGET,
    S_PI_DATA,
    S_PI_QUESTION,
    S_CHARREF,
    S_NAMED_REF,
    S_AMBIGUOUS_AMP,
    S_NUM_REF,
    S_HEX_START,
    S_HEX,
    S_DEC
} TokState;

typedef struct TokSink {
    void* ud;
    void (*chars)(void* ud, Str s);
    void (*token)(void* ud, const Token* t);
    bool (*in_foreign)(void* ud);
} TokSink;

typedef struct Segment {
    Buf b;
    size_t pos;
    bool open;
} Segment;

typedef struct RawAttr {
    Atom name;
    size_t off, len;
} RawAttr;

typedef struct Tokenizer {
    TokSink sink;
    TokState state, ret, text_state;
    Atom last_start;
    bool skip_lf;
    bool stop;
    bool is_end, self_closing, dup_attr, force_quirks, has_name, has_pub, has_sys;
    char quote;
    Buf name, tmp, data, vals, pub, sys;
    VEC(RawAttr) attrs;
    VEC(TokAttr) out;
    size_t val_off;
    AtomMap seen;
    u32 code;
    int ent_lo, ent_hi, ent_best;
    VEC(Segment) segs;
    Buf late;
    int depth;
    u32 lines;
    size_t counted;
} Tokenizer;

void tok_init(Tokenizer* t, TokSink sink);
void tok_free(Tokenizer* t);
void tok_feed(Tokenizer* t, Str s);
void tok_run(Tokenizer* t);
bool tok_at_end(const Tokenizer* t);
void tok_eof(Tokenizer* t);
u32 tok_line(Tokenizer* t);
void tok_set_text(Tokenizer* t, TokState s);
#endif
