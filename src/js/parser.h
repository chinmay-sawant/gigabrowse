#ifndef JS_PARSER_H
#define JS_PARSER_H
#include "internal.h"
#include <setjmp.h>

// clang-format off
#define PUNCTS(X) \
    X(LBRACE, "{") X(RBRACE, "}") X(LPAREN, "(") X(RPAREN, ")") X(LBRACK, "[") X(RBRACK, "]") \
    X(DOT, ".") X(ELLIPSIS, "...") X(SEMI, ";") X(COMMA, ",") \
    X(LT, "<") X(GT, ">") X(LE, "<=") X(GE, ">=") X(EQ, "==") X(NE, "!=") \
    X(SEQ, "===") X(SNE, "!==") X(ADD, "+") X(SUB, "-") X(MUL, "*") X(DIV, "/") X(MOD, "%") \
    X(EXP, "**") X(INC, "++") X(DEC, "--") \
    X(SHL, "<<") X(SHR, ">>") X(USHR, ">>>") X(BAND, "&") X(BOR, "|") X(BXOR, "^") \
    X(NOT, "!") X(BNOT, "~") X(ANDAND, "&&") X(OROR, "||") X(QQ, "??") \
    X(QUESTION, "?") X(QDOT, "?.") X(COLON, ":") X(ARROW, "=>") \
    X(ASSIGN, "=") X(ADD_A, "+=") X(SUB_A, "-=") X(MUL_A, "*=") X(DIV_A, "/=") X(MOD_A, "%=") \
    X(EXP_A, "**=") X(SHL_A, "<<=") X(SHR_A, ">>=") X(USHR_A, ">>>=") \
    X(BAND_A, "&=") X(BOR_A, "|=") X(BXOR_A, "^=") X(ANDAND_A, "&&=") X(OROR_A, "||=") \
    X(QQ_A, "?" "?=")
// clang-format on

typedef enum Tok {
    TK_EOF,
    TK_NUM,
    TK_BIGINT,
    TK_STR,
    TK_TEMPLATE,
    TK_IDENT,
    TK_PRIVATE,

#define X(n, s) TK_##n,
    PUNCTS(X)
#undef X
        TK_KW = 100
} Tok;
#define KW(n) (TK_KW + A_##n)

typedef struct Token {
    int type;
    u32 pos, end;
    u8 kw;
    bool nl, escaped, legacy_octal, tail, noctal89;
    JSValue val;
    JSValue raw;
    f64 num;
} Token;

typedef enum NodeType {
    N_NUM,
    N_STR,
    N_BIGINT,
    N_TEMPLATE,
    N_TAGGED,
    N_REGEX,
    N_IDENT,
    N_SUPER,
    N_NULL,
    N_TRUE,
    N_FALSE,
    N_ARRAY,
    N_OBJECT,
    N_PROP,
    N_FUNC,
    N_CLASS,
    N_UNARY,
    N_UPDATE,
    N_BINARY,
    N_LOGICAL,
    N_ASSIGN,
    N_COND,
    N_CALL,
    N_NEW,
    N_DOT,
    N_INDEX,
    N_PRIVDOT,
    N_PRIVIN,
    N_OPTCHAIN,
    N_SEQ,
    N_SPREAD,
    N_YIELD,
    N_AWAIT,
    N_IMPORTCALL,
    N_IMPORTMETA,
    N_HOLE,
    N_ARRPAT,
    N_OBJPAT,
    N_DEFAULT,
    N_REST,
    N_UNDEF,
    N_VAR,
    N_DECL,
    N_EXPR,
    N_BLOCK,
    N_IF,
    N_FOR,
    N_FORIN,
    N_FOROF,
    N_WHILE,
    N_DOWHILE,
    N_RETURN,
    N_BREAK,
    N_CONTINUE,
    N_THROW,
    N_TRY,
    N_SWITCH,
    N_CASE,
    N_LABEL,
    N_WITH,
    N_EMPTY,
    N_DEBUGGER,
    N_FUNCDECL,
    N_CLASSDECL,
    N_MEMBER,
    N_FIELDINIT,
    N_STATICBLOCK,
    N_EXPORTDEF
} NodeType;

enum {
    NF_PAREN          = 1,
    NF_COMPUTED       = 2,
    NF_SHORTHAND      = 4,
    NF_OPTIONAL       = 8,
    NF_DECL           = 16,
    NF_DYN            = 32,
    NF_CHECK          = 64,
    NF_PREFIX         = 128,
    NF_STAR           = 256,
    NF_AWAIT          = 512,
    NF_STATIC         = 1024,
    NF_HAS_INIT_ERR   = 2048,
    NF_IIFE           = 4096,
    NF_ASSIGN         = 8192,
    NF_TRAILING_COMMA = 16384,
    NF_CONST          = 32768
};
typedef struct Node Node;
typedef struct Var Var;
typedef struct Scope Scope;
typedef struct Func Func;
typedef struct ClassNode ClassNode;

struct Node {
    u8 type, op;
    u16 flags;
    u32 pos;
    u32 end;
    Node* next;

    union {
        struct {
            Node *a, *b, *c;

            union {
                Scope* scope;
                Node* d;
                Var* hoist;
                ClassNode* cls;
            };
        };

        struct {
            JSValue val;
            Var* var;
        };

        struct {
            f64 num;
        };

        struct {
            Func* fn;
        };

        struct {
            Node* obj;
            JSValue name;
        };
    };
};

enum { MD_METHOD = 1, MD_GETTER, MD_SETTER };

typedef enum VarKind {
    VK_VAR,
    VK_PARAM,
    VK_FUNC,
    VK_LET,
    VK_CONST,
    VK_CLASS,
    VK_BLOCKFN,
    VK_CATCH,
    VK_SELF,
    VK_PSEUDO,
    VK_PRIV,
    VK_IMPORT,
    VK_HIDDEN,
    VK_MARK,
    VK_GLOBAL_LEX
} VarKind;

#define VK_IS_LEX(k) ((k) >= VK_LET && (k) <= VK_CATCH)

enum {
    VF_CONST       = 1,
    VF_TDZ         = 2,
    VF_SELF        = 4,
    VF_PRIV_STATIC = 8,
    VF_PRIV_METHOD = 16,
    VF_PRIV_GET    = 32,
    VF_PRIV_SET    = 64
};

struct Var {
    JSValue name;
    u8 kind, vflags;
    bool captured, assigned, ext, dup;
    i32 reg, slot;
    i32 hops;
    u32 decl_end;
    Scope* scope;
    Var* next;
    struct FnList* last_fn;
};

typedef enum ScopeKind {
    SC_FUNC,
    SC_BODY,
    SC_BLOCK,
    SC_CATCH,
    SC_FOR,
    SC_SWITCH,
    SC_WITH,
    SC_CLASS,
    SC_SCRIPT,
    SC_MODULE,
    SC_EVAL
} ScopeKind;

typedef struct Ref {
    Node* id;
    struct Ref* next;
    bool crossed, dyn;
    struct Scope* skip;
} Ref;

typedef struct FnList {
    Node* fn;
    struct FnList* next;
} FnList;

struct Scope {
    u8 kind;
    bool has_eval, eval_vars, needs_env, strict, simple_catch, closed;
    Scope* parent;
    Func* fn;
    Var *vars, *vars_tail;
    u32 nvars;
    Var** hash;
    u32 hash_cap;
    Ref* refs;
    Scope *children, *sibling;
    FnList *funcs, *funcs_tail;
    FnList* cands;
    i32 env_reg;
    u32 nslots;
    ScopeInfo* info;
    bool info_done;
};

struct Func {
    u32 fflags;
    Func* outer;
    Scope *scope, *body_scope, *def_scope;
    JSValue name;
    Node *params, *body;
    bool strict, simple_params, expr_body, has_param_exprs, direct_eval, needs_outer, has_inner,
        no_arguments, has_await, iife, uses_args;
    u32 length, nparams;
    u32 src_start, src_end, params_start;
    u32 brace_count;
};

struct ClassNode {
    Scope* scope;
    Var* name_var;
    Func *inst, *stat;
    Node* ctor;
    JSValue name;
};

typedef struct Label {
    JSValue name;
    struct Label* next;
    bool loop;
    Func* fn;
} Label;

typedef struct ModEntry {
    JSValue import_name, local_name, export_name;
    i32 request;
    u32 pos;
    struct ModEntry* next;
} ModEntry;

typedef struct ModRequest {
    JSValue spec, type;
    struct ModRequest* next;
} ModRequest;

typedef struct Parser {
    JSContext* cx;
    JSRuntime* rt;
    Script* script;
    const char *src, *end;
    Arena arena;
    const char* p;
    Token tok;
    u32 prev_end;
    bool module, no_html;
    bool alone;
    Func* fn;
    Scope* scope;
    bool strict, in_function_ok, no_in;
    bool eval_new_target, eval_super_prop, eval_super_call, eval_no_args;
    u32 await_param;
    u32 last_yield, last_await, last_await_ident;
    u32 cover_err;
    const char* cover_msg;
    Label* labels;
    u32 loop_depth, switch_depth;
    ModEntry *imports, *imports_tail, *exports, *exports_tail;
    ModRequest* requests;
    u32 nrequests;
    u32 nhidden;
    ScopeInfo* outer;
    bool whole;
    u32 wanted;
    jmp_buf jb;
    int err_type;
    char err[256];
    u32 err_pos;
    bool too_deep;
} Parser;

_Noreturn void perr(Parser* P, u32 pos, const char* fmt, ...) PRINTF_LIKE(3, 4);
_Noreturn void perr_tok(Parser* P);
void lex_next(Parser* P);
void lex_regex(Parser* P, JSValue* pattern, JSValue* flags);
void lex_template_tail(Parser* P);
Str tok_text(Parser* P);
const char* tok_name(int type);
void parser_init(Parser* P, JSContext* cx, Script* s);
void parser_free(Parser* P);
Func* parse_program(Parser* P, CompileKind k);
Func* parse_lazy(Parser* P, FnCode* c);
Node* parse_call_expr_for_message(Parser* P);
typedef struct Preparsed Preparsed;
typedef struct PreparsedSet PreparsedSet;

enum { PRE_ASSIGN = 1, PRE_DYN = 2, PRE_BITS = 3 };

void preparse_keep(Script* s, const Func* f, const Ref* from, const Ref* to);
const JSValue* preparse_find(const Script* s, Func* f, u32* nrefs);
void preparse_drop(Script* s, u32 at);

/**
 * Tell whether a function is compiled together with the code around it, not at its first call.
 * @param f (const Func*)
 * @return (bool)
 */
static inline bool fn_eager(const Func* f) {
    enum { LAZY_MIN = 200 };

    return f->iife || f->src_end - f->src_start < LAZY_MIN ||
           f->fflags & (FN_FIELDS | FN_STATIC_BLOCK);
}

Var* scope_find(Scope* s, JSValue name);
void jm_attach(JSContext* cx, JSValue mod, Parser* P, Func* f);
#endif
