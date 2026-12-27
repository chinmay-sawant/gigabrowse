#include "base.h"
#include "os.h"
#include <stdarg.h>
#include <stdio.h>

enum {
    MAX_COLUMNS    = 100,
    MAX_COMPLEXITY = 25,
    MAX_LINES      = 120,
    MAX_NESTED_IFS = 64,
    FORMAT_JOBS    = 4,
    FORMAT_BATCH   = 20
};

#define BASELINE_PATH "tools/lint_baseline.h"

typedef enum TokenKind {
    TOK_WORD,
    TOK_NUMBER,
    TOK_STRING,
    TOK_PUNCT,
    TOK_COMMENT,
    TOK_DIRECTIVE
} TokenKind;

typedef struct Token {
    TokenKind kind;
    Str text;
    int line, last_line;
} Token;

typedef VEC(Token) TokenVec;
typedef VEC(int) IntVec;
typedef VEC(Str) StrVec;

typedef struct Param {
    Str name, type;
} Param;

typedef VEC(Param) ParamVec;

typedef enum FunctionKind { FN_DEFINITION, FN_MACRO_ENTRY, FN_PROTOTYPE } FunctionKind;

typedef struct Function {
    FunctionKind kind;
    Str name, signature, return_type;
    ParamVec params;
    int first, last;
    int comment_first, comment_last;
    int complexity, lines;
    Str new_summary;
} Function;

typedef VEC(Function) FunctionVec;

typedef struct Source {
    const char* path;
    Str text;
    TokenVec tokens;
    FunctionVec functions;
} Source;

typedef VEC(Source) SourceVec;

typedef struct DocTag {
    Str name, type, note;
} DocTag;

typedef struct Doc {
    bool is_docblock, has_return;
    StrVec summary;
    VEC(DocTag) params;
    DocTag result;
} Doc;

typedef enum Rule {
    RULE_MISSING,
    RULE_PARAM,
    RULE_RETURN,
    RULE_ORPHAN,
    RULE_TODO,
    RULE_COLUMNS,
    RULE_EM_DASH,
    RULE_STATEMENTS,
    RULE_COMPLEXITY,
    RULE_LENGTH,
    RULE_FORMAT,
    RULE_PLATFORM,
    RULE_WORDS,
    RULE_COUNT
} Rule;

static const char* const rule_names[RULE_COUNT] = {
    "missing",   "param",      "return", "orphan", "todo",     "columns", "em-dash",
    "statement", "complexity", "length", "format", "platform", "words"};

typedef struct ModuleCounts {
    Str name;
    int counts[RULE_COUNT];
} ModuleCounts;

typedef struct BaselineEntry {
    Str file, function;
    int complexity, lines;
} BaselineEntry;

typedef VEC(BaselineEntry) BaselineVec;

typedef struct Report {
    bool quiet;
    int total;
    VEC(ModuleCounts) modules;
} Report;

static Arena g_arena;

/**
 * Tell whether it is a character that may continue an identifier or a number.
 * @param c (int)
 * @return (bool)
 */
static bool is_word_char(int c) { return ch_alpha(c) || ch_digit(c) || c == '_' || c == '$'; }

/**
 * Return the offset after the quoted literal at `at`. An unclosed one ends at its line's end.
 * @param text (Str)
 * @param at (size_t)
 * @return (size_t)
 */
static size_t skip_quoted(Str text, size_t at) {
    char quote = text.p[at++];
    while (at < text.n && text.p[at] != '\n') {
        if (text.p[at] == '\\' && at + 1 < text.n)
            at++;
        else if (text.p[at] == quote)
            return at + 1;
        at++;
    }
    return at;
}

/**
 * Return the offset after the comment at `at`, or `at` itself when no comment starts there.
 * @param text (Str)
 * @param at (size_t)
 * @return (size_t)
 */
static size_t skip_comment(Str text, size_t at) {
    Str rest = str_sub(text, at, text.n);
    if (str_starts(rest, S("//"))) {
        ptrdiff_t end = str_find_ch(rest, '\n');
        return end < 0 ? text.n : at + (size_t)end;
    }
    if (!str_starts(rest, S("/*")))
        return at;
    ptrdiff_t end = str_find(str_sub(rest, 2, rest.n), S("*/"));
    return end < 0 ? text.n : at + (size_t)end + 4;
}

/**
 * Return the offset of the newline that ends the preprocessor directive at `at`.
 * @param text (Str)
 * @param at (size_t)
 * @return (size_t)
 */
static size_t skip_directive(Str text, size_t at) {
    while (at < text.n && text.p[at] != '\n') {
        size_t after = skip_comment(text, at);
        if (after > at)
            at = after;
        else if (text.p[at] == '\\')
            at += 2;
        else if (text.p[at] == '"' || text.p[at] == '\'')
            at = skip_quoted(text, at);
        else
            at++;
    }
    return MIN(at, text.n);
}

/**
 * Return the offset after the number at `at`; signed exponents and digit separators belong to it.
 * @param text (Str)
 * @param at (size_t)
 * @return (size_t)
 */
static size_t skip_number(Str text, size_t at) {
    bool hex = at + 1 < text.n && ch_lower(text.p[at + 1]) == 'x';
    for (at++; at < text.n; at++) {
        int c = text.p[at], before = ch_lower(text.p[at - 1]);
        bool exponent = (c == '+' || c == '-') && before == (hex ? 'p' : 'e');
        if (!is_word_char(c) && c != '.' && !exponent)
            break;
    }
    return at;
}

/**
 * Return the length of the punctuator at the start of `rest`. Only the ones that a rule looks for
 * are longer than one character.
 * @param rest (Str)
 * @return (size_t)
 */
static size_t punct_length(Str rest) {
    if (str_starts(rest, S("...")))
        return 3;
    return str_starts(rest, S("&&")) || str_starts(rest, S("||")) ? 2 : 1;
}

/**
 * Return the offset after the token at `at` and store what kind it is.
 * @param text (Str)
 * @param at (size_t)
 * @param line_start (bool)
 * @param kind (TokenKind*)
 * @return (size_t)
 */
static size_t next_token(Str text, size_t at, bool line_start, TokenKind* kind) {
    int c        = text.p[at];
    size_t after = skip_comment(text, at);
    if (after > at) {
        *kind = TOK_COMMENT;
        return after;
    }
    if (c == '#' && line_start) {
        *kind = TOK_DIRECTIVE;
        return skip_directive(text, at);
    }
    if (c == '"' || c == '\'') {
        *kind = TOK_STRING;
        return skip_quoted(text, at);
    }
    if (ch_digit(c)) {
        *kind = TOK_NUMBER;
        return skip_number(text, at);
    }
    if (!is_word_char(c)) {
        *kind = TOK_PUNCT;
        return at + punct_length(str_sub(text, at, text.n));
    }
    *kind = TOK_WORD;
    while (at < text.n && is_word_char(text.p[at]))
        at++;
    return at;
}

/**
 * Split C source into tokens, which borrow `text`. A directive with its continuation lines is one.
 * @param text (Str)
 * @return (TokenVec)
 */
static TokenVec scan(Str text) {
    TokenVec tokens = {0};
    int line        = 1;
    bool line_start = true;
    size_t at       = 0;
    while (at < text.n) {
        if (ch_ws(text.p[at]) || text.p[at] == '\\') {
            line_start |= text.p[at] == '\n';
            line += text.p[at++] == '\n';
            continue;
        }
        Token token = {.line = line};
        size_t end  = next_token(text, at, line_start, &token.kind);
        token.text  = str_sub(text, at, end);
        for (; at < end; at++)
            line += text.p[at] == '\n';
        token.last_line = line;
        line_start      = line_start && token.kind == TOK_COMMENT;
        vec_push(&tokens, token);
    }
    return tokens;
}

/**
 * Tell whether the token is exactly this text; comments and strings never match a word or
 * punctuator.
 * @param token (const Token*)
 * @param text (const char*)
 * @return (bool)
 */
static bool token_is(const Token* token, const char* text) {
    return str_eq(token->text, str_c(text));
}

/**
 * Tell whether the token is one of the words of a NULL-terminated list.
 * @param token (const Token*)
 * @param words (const char* const*)
 * @return (bool)
 */
static bool token_in(const Token* token, const char* const* words) {
    for (; *words; words++)
        if (token_is(token, *words))
            return true;
    return false;
}

/**
 * Tell whether it is tokens the compiler's parser sees, as opposed to comments and directives.
 * @param token (const Token*)
 * @return (bool)
 */
static bool is_code(const Token* token) {
    return token->kind != TOK_COMMENT && token->kind != TOK_DIRECTIVE;
}

/**
 * Tell whether it is an identifier written like a macro: capitals, digits and underscores only.
 * @param token (const Token*)
 * @return (bool)
 */
static bool is_macro_name(const Token* token) {
    if (token->kind != TOK_WORD)
        return false;
    for (size_t i = 0; i < token->text.n; i++)
        if (token->text.p[i] >= 'a' && token->text.p[i] <= 'z')
            return false;
    return true;
}

typedef struct IfStack {
    int depth[MAX_NESTED_IFS];
    int n;
    bool skipping;
    int skipped_ifs;
} IfStack;

/**
 * Follow a directive: each branch of an #if starts again from the brace depth the #if had.
 * @param ifs (IfStack*)
 * @param directive (Str)
 * @param depth (int*)
 * @return (void)
 */
static void follow_directive(IfStack* ifs, Str directive, int* depth) {
    Str word = str_trim(str_sub(directive, 1, directive.n));
    if (str_starts(word, S("if"))) {
        if (ifs->skipping)
            ifs->skipped_ifs++;
        else if (ifs->n < MAX_NESTED_IFS)
            ifs->depth[ifs->n++] = *depth;
    } else if (str_starts(word, S("el")) && !ifs->skipping) {
        if (ifs->n)
            *depth = ifs->depth[ifs->n - 1];
        else
            ifs->skipping = true;
    } else if (str_starts(word, S("endif"))) {
        if (ifs->skipping)
            ifs->skipping = ifs->skipped_ifs-- > 0;
        else if (ifs->n)
            ifs->n--;
        if (!ifs->skipping)
            ifs->skipped_ifs = 0;
    }
}

/**
 * Return the index of the brace that closes the one at `open`, or of the last token.
 * @param tokens (const TokenVec*)
 * @param open (int)
 * @return (int)
 */
static int matching_brace(const TokenVec* tokens, int open) {
    IfStack ifs = {0};
    int depth   = 0;
    for (int i = open; i < (int)tokens->n; i++) {
        const Token* token = &tokens->p[i];
        if (token->kind == TOK_DIRECTIVE)
            follow_directive(&ifs, token->text, &depth);
        if (token->kind != TOK_PUNCT || ifs.skipping)
            continue;
        depth += token_is(token, "{") - token_is(token, "}");
        if (depth == 0)
            return i;
    }
    return (int)tokens->n - 1;
}

typedef struct Span {
    const Token* p;
    int n;
} Span;

/**
 * Return the tokens from index `from` up to but not including `to`.
 * @param span (Span)
 * @param from (int)
 * @param to (int)
 * @return (Span)
 */
static Span sub_span(Span span, int from, int to) { return (Span){span.p + from, to - from}; }

/**
 * Return the index of the parenthesis that opens the one closed at `close`, or -1.
 * @param span (Span)
 * @param close (int)
 * @return (int)
 */
static int matching_open(Span span, int close) {
    int depth = 0;
    for (int i = close; i >= 0; i--) {
        depth += token_is(&span.p[i], ")") - token_is(&span.p[i], "(");
        if (depth == 0)
            return i;
    }
    return -1;
}

/**
 * Return the index of the parenthesis that closes the one opened at `open`, or -1.
 * @param span (Span)
 * @param open (int)
 * @return (int)
 */
static int matching_close(Span span, int open) {
    int depth = 0;
    for (int i = open; i < span.n; i++) {
        depth += token_is(&span.p[i], "(") - token_is(&span.p[i], ")");
        if (depth == 0)
            return i;
    }
    return -1;
}

/**
 * Tell whether the project's formatting puts a space between two tokens of a type.
 * @param left (const Token*)
 * @param right (const Token*)
 * @param after (const Token*) the token after `right`, or NULL
 * @return (bool)
 */
static bool spaced(const Token* left, const Token* right, const Token* after) {
    bool right_word = right->kind == TOK_WORD || right->kind == TOK_NUMBER;
    if (token_is(left, ","))
        return true;
    if (token_is(left, "*"))
        return right_word || token_is(right, "(");
    if (left->kind == TOK_WORD || left->kind == TOK_NUMBER)
        return right_word || (token_is(right, "(") && after && token_is(after, "*"));
    return token_is(left, ")") && right_word;
}

/**
 * Write a span as the formatter would, without the token at index `omit` (-1 for none).
 * @param span (Span)
 * @param omit (int)
 * @return (Str) in the arena
 */
static Str render(Span span, int omit) {
    Buf out           = {0};
    const Token* left = NULL;
    for (int i = 0; i < span.n; i++) {
        if (i == omit)
            continue;
        const Token* after = i + 1 < span.n ? &span.p[i + 1] : NULL;
        if (left && spaced(left, &span.p[i], after))
            buf_putc(&out, ' ');
        buf_puts(&out, span.p[i].text);
        left = &span.p[i];
    }
    Str text = arena_str(&g_arena, buf_str(&out));
    buf_free(&out);
    return text;
}

/**
 * Return the index of the name a parameter declares, or -1 when it is unnamed.
 * @param span (Span)
 * @return (int)
 */
static int param_name(Span span) {
    static const char* const type_words[] = {"void",   "char",  "short",    "int",  "long", "float",
                                             "double", "const", "unsigned", "bool", NULL};
    int name                              = span.n - 1;
    for (int i = 0; i + 1 < span.n; i++) {
        if (!token_is(&span.p[i], "(") || !token_is(&span.p[i + 1], "*"))
            continue;
        name = i + 1;
        while (name + 1 < span.n &&
               (token_is(&span.p[name + 1], "*") || span.p[name + 1].kind == TOK_WORD))
            name++;
        return span.p[name].kind == TOK_WORD && !token_in(&span.p[name], type_words) ? name : -1;
    }
    while (name > 0 && token_is(&span.p[name], "]")) {
        while (name > 0 && !token_is(&span.p[name], "["))
            name--;
        name--;
    }
    bool named = name > 0 && span.p[name].kind == TOK_WORD && !token_in(&span.p[name], type_words);
    return named ? name : -1;
}

/**
 * Split a parameter list, without its parentheses, into names and types. `void`, `...` and unnamed
 * parameters have nothing to document and are left out.
 * @param list (Span)
 * @return (ParamVec)
 */
static ParamVec parse_params(Span list) {
    ParamVec params = {0};
    int depth = 0, start = 0;
    for (int i = 0; i <= list.n; i++) {
        if (i < list.n) {
            depth += token_is(&list.p[i], "(") - token_is(&list.p[i], ")");
            if (depth || !token_is(&list.p[i], ","))
                continue;
        }
        Span one = sub_span(list, start, i);
        int name = param_name(one);
        if (name >= 0)
            vec_push(&params, (Param){one.p[name].text, render(one, name)});
        start = i + 1;
    }
    return params;
}

/**
 * Return the type of a declaration without storage classes, attributes and qualifier macros.
 * @param span (Span)
 * @return (Str) in the arena
 */
static Str parse_return_type(Span span) {
    static const char* const dropped[] = {"static",   "extern",   "inline", "_Noreturn",
                                          "noreturn", "register", NULL};
    static const char* const calls[]   = {"CALLBACK", "WINAPI", NULL};
    TokenVec kept                      = {0};
    for (int i = 0; i < span.n; i++) {
        bool called = i + 1 < span.n && token_is(&span.p[i + 1], "(");
        if (token_is(&span.p[i], "__attribute__") || (called && is_macro_name(&span.p[i]))) {
            int close = matching_close(span, i + 1);
            i         = close < 0 ? span.n : close;
            continue;
        }
        bool prefix_macro = i + 1 < span.n && is_macro_name(&span.p[i]) &&
                            span.p[i + 1].kind == TOK_WORD && !token_in(&span.p[i + 1], calls);
        if (!prefix_macro && !token_in(&span.p[i], dropped) && !token_in(&span.p[i], calls))
            vec_push(&kept, span.p[i]);
    }
    Str type = render((Span){kept.p, (int)kept.n}, -1);
    vec_free(&kept);
    return type;
}

/**
 * Return how many leading tokens are macro calls that need no semicolon, such as table rows.
 * @param span (Span)
 * @return (int)
 */
static int leading_macro_calls(Span span) {
    int from = 0;
    while (from + 1 < span.n && is_macro_name(&span.p[from]) && token_is(&span.p[from + 1], "(")) {
        int close = matching_close(span, from + 1);
        if (close < 0 || close + 1 >= span.n || span.p[close + 1].kind != TOK_WORD)
            break;
        const Token* next = &span.p[close + 1];
        bool another      = close + 2 < span.n && is_macro_name(next) && token_is(&next[1], "(");
        if (next->line == span.p[close].last_line && !another)
            break;
        from = close + 1;
    }
    return from;
}

/**
 * Return the index of the parenthesis that ends the parameter list, looking past attributes that
 * follow it, or -1.
 * @param span (Span)
 * @return (int)
 */
static int params_end(Span span) {
    int close = span.n - 1;
    while (close > 0 && token_is(&span.p[close], ")")) {
        int open = matching_open(span, close);
        if (open < 2)
            break;
        const Token* callee = &span.p[open - 1];
        bool attribute      = token_is(callee, "__attribute__") || is_macro_name(callee);
        if (!attribute || !token_is(&span.p[open - 2], ")"))
            break;
        close = open - 2;
    }
    return close > 0 && token_is(&span.p[close], ")") ? close : -1;
}

/**
 * Read a declaration such as `static int f(int a)`. False when it does not declare a function.
 * @param span (Span)
 * @param function (Function*) receives name, signature, types and kind
 * @return (bool)
 */
static bool parse_signature(Span span, Function* function) {
    static const char* const not_types[] = {"struct", "union", "enum", "typedef", "=", NULL};
    int close                            = params_end(span);
    int open                             = close < 0 ? -1 : matching_open(span, close);
    if (open < 1)
        return false;
    Span result = sub_span(span, 0, open - 1);
    if (token_is(&span.p[open - 1], ")")) {
        int outer = matching_open(span, open - 1);
        int inner = open - 2;
        if (outer < 0 || !token_is(&span.p[inner], ")"))
            return false;
        int inner_open = matching_open(span, inner);
        if (inner_open < outer + 2)
            return false;
        TokenVec type = {0};
        for (int i = 0; i <= close; i++)
            if (i < inner_open - 1 || i > inner)
                vec_push(&type, span.p[i]);
        function->return_type = parse_return_type((Span){type.p, (int)type.n});
        open                  = inner_open;
        close                 = inner;
        result                = sub_span(span, 0, outer);
    } else {
        function->return_type = parse_return_type(result);
    }
    const Token* name = &span.p[open - 1];
    if (name->kind != TOK_WORD || token_is(name, "__attribute__") ||
        token_is(&span.p[0], "typedef"))
        return false;
    if (open > 1 && token_in(&span.p[open - 2], not_types))
        return false;
    bool entry          = function->return_type.n == 0;
    function->kind      = entry ? FN_MACRO_ENTRY : FN_DEFINITION;
    function->signature = render(sub_span(span, 0, span.n), -1);
    function->name      = entry ? render(sub_span(span, open - 1, close + 1), -1) : name->text;
    function->params    = parse_params(sub_span(span, open + 1, close));
    return true;
}

/**
 * Tell whether it is `/ **` comments, the ones that document what follows them.
 * @param text (Str)
 * @return (bool)
 */
static bool is_docblock(Str text) {
    return text.n > 4 && str_starts(text, S("/**")) && text.p[3] != '*' && text.p[3] != '/';
}

/**
 * Tell whether a comment holds @param or @return lines.
 * @param text (Str)
 * @return (bool)
 */
static bool has_tags(Str text) {
    return str_find(text, S("@param")) >= 0 || str_find(text, S("@return")) >= 0;
}

/**
 * Tell whether it is a plain comment that describes a section, the file or the formatter's mode
 * rather than the function below it.
 * @param text (Str)
 * @return (bool)
 */
static bool is_section_comment(Str text) {
    size_t at = 2;
    while (at < text.n && (ch_ws(text.p[at]) || text.p[at] == '*'))
        at++;
    Str body = str_sub(text, at, text.n);
    return str_starts(body, S("---")) || str_starts(body, S("===")) ||
           str_find(body, S("clang-format o")) >= 0 || body.n <= 2;
}

/**
 * Store which comment above a function belongs to it. A docblock with tags may stand apart by blank
 * lines; a plain comment has to touch the function.
 * @param source (const Source*)
 * @param function (Function*)
 * @return (void)
 */
static void attach_comment(const Source* source, Function* function) {
    const Token* tokens     = source->tokens.p;
    int at                  = function->first - 1;
    function->comment_first = function->comment_last = -1;
    if (at < 0 || tokens[at].kind != TOK_COMMENT ||
        (at > 0 && tokens[at - 1].last_line == tokens[at].line))
        return;
    int gap         = tokens[function->first].line - tokens[at].last_line;
    bool documented = is_docblock(tokens[at].text);
    if (gap > 1 && !(documented && has_tags(tokens[at].text)))
        return;
    int first = at;
    while (str_starts(tokens[at].text, S("//")) && first > 0 &&
           str_starts(tokens[first - 1].text, S("//")) &&
           tokens[first - 1].line == tokens[first].line - 1 &&
           (first < 2 || tokens[first - 2].last_line < tokens[first - 1].line) &&
           !is_section_comment(tokens[first - 1].text))
        first--;
    if (!documented && (first == 0 || is_section_comment(tokens[first].text)))
        return;
    function->comment_first = first;
    function->comment_last  = at;
}

/**
 * Return the cyclomatic complexity of the tokens in a function body: one, plus one per decision.
 * @param tokens (const TokenVec*)
 * @param first (int)
 * @param last (int)
 * @return (int)
 */
static int complexity_of(const TokenVec* tokens, int first, int last) {
    static const char* const decisions[] = {"if", "for", "while", "case", "&&", "||", "?", NULL};
    int complexity                       = 1;
    for (int i = first; i <= last; i++)
        complexity += tokens->p[i].kind != TOK_COMMENT && token_in(&tokens->p[i], decisions);
    return complexity;
}

/**
 * Add the function whose declaration is `declaration` to the source, if it is one. `end` is the
 * brace that opens the body, or the semicolon of a prototype.
 * @param source (Source*)
 * @param declaration (const IntVec*) indices of its code tokens
 * @param end (int)
 * @param last (int) the last token of the function
 * @return (bool)
 */
static bool add_function(Source* source, const IntVec* declaration, int end, int last) {
    const TokenVec* tokens = &source->tokens;
    TokenVec code          = {0};
    for (size_t i = 0; i < declaration->n; i++)
        vec_push(&code, tokens->p[declaration->p[i]]);
    Span span = {code.p, (int)code.n};
    int skip  = leading_macro_calls(span);
    span      = sub_span(span, skip, span.n);

    Function function = {.last = last};
    bool found        = span.n > 0 && parse_signature(span, &function);
    vec_free(&code);
    if (!found)
        return false;
    function.first = declaration->p[skip];
    attach_comment(source, &function);
    if (end == last) {
        if (function.comment_last < 0 || !has_tags(tokens->p[function.comment_last].text))
            return false;
        function.kind = FN_PROTOTYPE;
    } else {
        function.complexity = complexity_of(tokens, end, last);
        function.lines      = tokens->p[last].line - tokens->p[function.first].line + 1;
    }
    vec_push(&source->functions, function);
    return true;
}

/**
 * Find every function definition of a scanned source, and the documented prototypes.
 * @param source (Source*)
 * @return (void)
 */
static void find_functions(Source* source) {
    const TokenVec* tokens = &source->tokens;
    IntVec declaration     = {0};
    int parens             = 0;
    bool assigned          = false;
    for (int i = 0; i < (int)tokens->n; i++) {
        const Token* token = &tokens->p[i];
        if (!is_code(token))
            continue;
        parens += token_is(token, "(") - token_is(token, ")");
        bool opens = parens == 0 && token_is(token, "{");
        bool ends  = parens == 0 && (token_is(token, ";") || token_is(token, "}"));
        assigned |= parens == 0 && token_is(token, "=");
        if (!opens && !ends) {
            vec_push(&declaration, i);
            continue;
        }
        if (opens) {
            bool linkage = declaration.n == 2 && token_is(&tokens->p[declaration.p[0]], "extern");
            int close    = matching_brace(tokens, i);
            ends         = linkage || (!assigned && add_function(source, &declaration, i, close));
            i            = linkage ? i : close;
        } else if (!assigned && declaration.n) {
            add_function(source, &declaration, i, i);
        }
        if (ends) {
            declaration.n = 0;
            assigned      = false;
        }
    }
    vec_free(&declaration);
}

/**
 * Return one line of a comment without its delimiters and the star in front.
 * @param line (Str)
 * @return (Str)
 */
static Str comment_line(Str line) {
    line = str_trim(line);
    if (str_starts(line, S("/**")) || str_starts(line, S("/*")) || str_starts(line, S("//")))
        line = str_sub(line, str_starts(line, S("/**")) ? 3 : 2, line.n);
    else if (str_starts(line, S("*")) && !str_starts(line, S("*/")))
        line = str_sub(line, 1, line.n);
    if (str_ends(line, S("*/")))
        line = str_sub(line, 0, line.n - 2);
    if (str_starts(line, S(" ")))
        line = str_sub(line, 1, line.n);
    while (line.n && ch_ws(line.p[line.n - 1]))
        line.n--;
    return line;
}

/**
 * Return the text of a tag line after the tag's word, or an empty Str with NULL when it is none.
 * @param line (Str)
 * @param tag (Str)
 * @return (Str)
 */
static Str after_tag(Str line, Str tag) {
    line = str_trim(line);
    if (!str_starts(line, tag))
        return (Str){0};
    line = str_sub(line, tag.n, line.n);
    if (str_starts(line, S("s")))
        line = str_sub(line, 1, line.n);
    if (str_starts(line, S("["))) {
        ptrdiff_t close = str_find_ch(line, ']');
        line            = close < 0 ? line : str_sub(line, (size_t)close + 1, line.n);
    }
    return line.n && !ch_ws(line.p[0]) ? (Str){0} : str_trim(line);
}

/**
 * Split the text of a tag: a name when it has one, a type in parentheses, a note.
 * @param text (Str)
 * @param named (bool)
 * @return (DocTag)
 */
static DocTag parse_tag(Str text, bool named) {
    DocTag tag = {0};
    size_t at  = 0;
    while (named && at < text.n && is_word_char(text.p[at]))
        at++;
    tag.name  = str_sub(text, 0, at);
    text      = str_trim(str_sub(text, at, text.n));
    int depth = 0;
    if (str_starts(text, S("(")))
        for (size_t i = 0; i < text.n; i++) {
            depth += (text.p[i] == '(') - (text.p[i] == ')');
            if (depth)
                continue;
            tag.type = str_sub(text, 1, i);
            text     = str_trim(str_sub(text, i + 1, text.n));
            break;
        }
    tag.note = text;
    return tag;
}

/**
 * Add the text of a finished tag to the docblock.
 * @param doc (Doc*)
 * @param text (Buf*) emptied
 * @param is_param (bool)
 * @return (void)
 */
static void finish_tag(Doc* doc, Buf* text, bool is_param) {
    DocTag tag = parse_tag(arena_str(&g_arena, buf_str(text)), is_param);
    if (is_param)
        vec_push(&doc->params, tag);
    else
        doc->result = tag;
    text->n = 0;
}

/**
 * Take the comment above a function apart. Lines that belong to no @param or @return are summary.
 * @param source (const Source*)
 * @param function (const Function*)
 * @return (Doc)
 */
static Doc read_doc(const Source* source, const Function* function) {
    Doc doc = {0};
    if (function->comment_first < 0)
        return doc;
    const Token* first = &source->tokens.p[function->comment_first];
    const Token* last  = &source->tokens.p[function->comment_last];
    Str text           = {first->text.p, (size_t)(last->text.p + last->text.n - first->text.p)};
    doc.is_docblock    = is_docblock(text);

    enum { NO_TAG, PARAM_TAG, RETURN_TAG } open = NO_TAG;

    Buf tag = {0};
    while (text.n) {
        ptrdiff_t end = str_find_ch(text, '\n');
        size_t length = end < 0 ? text.n : (size_t)end;
        Str line      = comment_line(str_sub(text, 0, length));
        text          = str_sub(text, MIN(length + 1, text.n), text.n);
        Str param     = after_tag(line, S("@param"));
        Str result    = after_tag(line, S("@return"));
        if (open && line.n && !str_starts(str_trim(line), S("@"))) {
            buf_putc(&tag, ' ');
            buf_puts(&tag, str_trim(line));
            continue;
        }
        if (open)
            finish_tag(&doc, &tag, open == PARAM_TAG);
        open = param.p ? PARAM_TAG : result.p ? RETURN_TAG : NO_TAG;
        doc.has_return |= open == RETURN_TAG;
        if (open)
            buf_puts(&tag, param.p ? param : result);
        else if (line.n || doc.summary.n)
            vec_push(&doc.summary, line);
    }
    if (open)
        finish_tag(&doc, &tag, open == PARAM_TAG);
    while (doc.summary.n && vec_last(&doc.summary).n == 0)
        vec_pop(&doc.summary);
    buf_free(&tag);
    return doc;
}

/**
 * Tell whether the summary still has to be written.
 * @param doc (const Doc*)
 * @return (bool)
 */
static bool needs_summary(const Doc* doc) {
    return !doc->summary.n || str_starts(str_trim(doc->summary.p[0]), S("TODO"));
}

/**
 * Tell whether two types are the same apart from white space.
 * @param a (Str)
 * @param b (Str)
 * @return (bool)
 */
static bool same_type(Str a, Str b) {
    size_t i = 0, j = 0;
    for (;; i++, j++) {
        while (i < a.n && ch_ws(a.p[i]))
            i++;
        while (j < b.n && ch_ws(b.p[j]))
            j++;
        if (i >= a.n || j >= b.n)
            return i >= a.n && j >= b.n;
        if (a.p[i] != b.p[j])
            return false;
    }
}

/**
 * Return the number of characters, not bytes, in a line.
 * @param line (Str)
 * @return (int)
 */
static int columns_of(Str line) {
    int columns = 0;
    for (size_t i = 0; i < line.n; i++)
        columns += ((u8)line.p[i] & 0xC0) != 0x80;
    return columns;
}

/**
 * Put a space into comment delimiters, which would end the comment or draw a warning.
 * @param text (Str)
 * @return (Str) in the arena
 */
static Str without_delimiters(Str text) {
    Buf out = {0};
    for (size_t i = 0; i < text.n; i++) {
        Str pair = str_sub(text, i ? i - 1 : 0, i + 1);
        if (str_eq(pair, S("*/")) || str_eq(pair, S("/*")))
            buf_putc(&out, ' ');
        buf_putc(&out, text.p[i]);
    }
    Str result = arena_str(&g_arena, buf_str(&out));
    buf_free(&out);
    return result;
}

/**
 * Append words as docblock lines within the column limit.
 * @param out (Buf*)
 * @param text (Str)
 * @param indent (const char*) put in front of every line but the first
 * @return (void)
 */
static void put_wrapped(Buf* out, Str text, const char* indent) {
    int column = 2;
    text       = without_delimiters(text);
    buf_puts(out, S(" *"));
    while (text.n) {
        size_t length = 0;
        while (length < text.n && !ch_ws(text.p[length]))
            length++;
        Str word = str_sub(text, 0, length);
        int need = columns_of(word) + 1;
        if (column > 2 && column + need > MAX_COLUMNS) {
            buf_printf(out, "\n *%s", indent);
            column = 2 + (int)strlen(indent);
        }
        buf_putc(out, ' ');
        buf_puts(out, word);
        column += need;
        while (length < text.n && ch_ws(text.p[length]))
            length++;
        text = str_sub(text, length, text.n);
    }
    buf_putc(out, '\n');
}

/**
 * Tell whether a summary line starts a new paragraph or list item, so it must not be joined to
 * others.
 * @param line (Str)
 * @return (bool)
 */
static bool starts_paragraph(Str line) {
    return !line.n || ch_ws(line.p[0]) || str_starts(line, S("- ")) || str_starts(line, S("* "));
}

/**
 * Append the summary. The author's line breaks stay unless a line of the paragraph is too long.
 * @param out (Buf*)
 * @param lines (const StrVec*)
 * @return (void)
 */
static void put_summary(Buf* out, const StrVec* lines) {
    for (size_t i = 0; i < lines->n;) {
        size_t end    = i + 1;
        bool too_long = columns_of(lines->p[i]) + 3 > MAX_COLUMNS;
        for (; end < lines->n && !starts_paragraph(lines->p[end]); end++)
            too_long |= columns_of(lines->p[end]) + 3 > MAX_COLUMNS;
        bool unsafe   = false;
        Buf paragraph = {0};
        for (size_t line = i; line < end; line++) {
            unsafe |= str_find(lines->p[line], S("/*")) >= 0;
            unsafe |= str_find(lines->p[line], S("*/")) >= 0;
            if (line > i)
                buf_putc(&paragraph, ' ');
            buf_puts(&paragraph, lines->p[line]);
        }
        if (too_long || unsafe)
            put_wrapped(out, buf_str(&paragraph), "");
        else
            for (size_t line = i; line < end; line++)
                buf_printf(out, " *%s%.*s\n", lines->p[line].n ? " " : "", STR_ARG(lines->p[line]));
        buf_free(&paragraph);
        i = end;
    }
}

/**
 * Append one @param or @return line.
 * @param out (Buf*)
 * @param head (Str) the tag and the name
 * @param type (Str)
 * @param note (Str) may be empty
 * @return (void)
 */
static void put_tag(Buf* out, Str head, Str type, Str note) {
    Buf line = {0};
    buf_printf(&line, "%.*s (%.*s)", STR_ARG(head), STR_ARG(type));
    if (note.n)
        buf_printf(&line, " %.*s", STR_ARG(note));
    put_wrapped(out, buf_str(&line), "    ");
    buf_free(&line);
}

/**
 * Append the docblock of a function: the old prose and notes, with tags made from the signature.
 * @param out (Buf*)
 * @param function (const Function*)
 * @param doc (const Doc*) what stood there before
 * @return (void)
 */
static void put_docblock(Buf* out, const Function* function, const Doc* doc) {
    buf_puts(out, S("/**\n"));
    if (function->new_summary.n)
        put_wrapped(out, function->new_summary, "");
    else if (doc->summary.n)
        put_summary(out, &doc->summary);
    else
        buf_puts(out, S(" * TODO\n"));
    for (size_t i = 0; i < function->params.n; i++) {
        const Param* param = &function->params.p[i];
        Str note           = {0};
        for (size_t j = 0; j < doc->params.n; j++)
            if (str_eq(doc->params.p[j].name, param->name))
                note = doc->params.p[j].note;
        put_tag(out, arena_printf(&g_arena, "@param %.*s", STR_ARG(param->name)), param->type,
                note);
    }
    put_tag(out, S("@return"), function->return_type, doc->result.note);
    buf_puts(out, S(" */\n"));
}

/**
 * Compare two paths for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int compare_paths(const void* a, const void* b) { return str_cmp(*(Str*)a, *(Str*)b); }

/**
 * Add a file, or every .c and .h file below a directory.
 * @param paths (StrVec*)
 * @param path (Str)
 * @return (void)
 */
static void collect_paths(StrVec* paths, Str path) {
    while (str_starts(path, S("./")))
        path = str_sub(path, 2, path.n);
    path       = arena_str(&g_arena, path);
    OsDir* dir = os_dir_open(path.p);
    if (!dir) {
        vec_push(paths, path);
        return;
    }
    for (const char* entry; (entry = os_dir_next(dir));) {
        Str name = str_c(entry);
        if (str_starts(name, S(".")))
            continue;
        Str child = arena_printf(&g_arena, "%.*s/%.*s", STR_ARG(path), STR_ARG(name));
        OsStat st;
        if (str_ends(name, S(".c")) || str_ends(name, S(".h")) || (os_stat(child.p, &st) && st.dir))
            collect_paths(paths, child);
    }
    os_dir_close(dir);
}

/**
 * Tell whether it is the output of a tools/gen_* program, which says so in its first line.
 * @param text (Str)
 * @return (bool)
 */
static bool is_generated(Str text) {
    ptrdiff_t end = str_find_ch(text, '\n');
    Str line      = str_sub(text, 0, end < 0 ? text.n : (size_t)end);
    return str_starts(line, S("/* Generated by ")) || str_find(line, S(" - generated by ")) >= 0;
}

/**
 * Scan a text and find its functions.
 * @param path (const char*)
 * @param text (Str) borrowed
 * @return (Source)
 */
static Source parse_source(const char* path, Str text) {
    Source source = {.path = path, .text = text, .tokens = scan(text)};
    find_functions(&source);
    return source;
}

/**
 * Read the hand-written sources named by the arguments, or the whole project without arguments.
 * Exits when a file cannot be read.
 * @param count (int)
 * @param args (char**)
 * @return (SourceVec)
 */
static SourceVec load_sources(int count, char** args) {
    static char* const roots[] = {"include", "src", "tests", "tools"};
    StrVec paths               = {0};
    for (int i = 0; i < (count ? count : (int)ARRAY_LEN(roots)); i++)
        collect_paths(&paths, str_c(count ? args[i] : roots[i]));
    qsort(paths.p, paths.n, sizeof *paths.p, compare_paths);
    SourceVec sources = {0};
    for (size_t i = 0; i < paths.n; i++) {
        Buf text = {0};
        if (!file_read(paths.p[i].p, &text)) {
            fprintf(stderr, "lint: cannot read %s\n", paths.p[i].p);
            exit(2);
        }
        if (!is_generated(buf_str(&text)))
            vec_push(&sources, parse_source(paths.p[i].p, buf_str(&text)));
    }
    return sources;
}

/**
 * Return the module of a path: src/<name>, or its first directory.
 * @param path (const char*)
 * @return (Str)
 */
static Str module_of(const char* path) {
    Str whole       = str_c(path);
    size_t from     = str_starts(whole, S("src/")) ? 4 : 0;
    ptrdiff_t slash = str_find_ch(str_sub(whole, from, whole.n), '/');
    return slash < 0 ? S(".") : str_sub(whole, 0, from + (size_t)slash);
}

/**
 * Count a finding, and print it unless only the counts were asked for.
 * @param report (Report*)
 * @param source (const Source*)
 * @param line (int)
 * @param rule (Rule)
 * @param format (const char*)
 * @return (void)
 */
static PRINTF_LIKE(5, 6) void finding(Report* report, const Source* source, int line, Rule rule,
                                      const char* format, ...) {
    Str name  = module_of(source->path);
    size_t at = 0;
    while (at < report->modules.n && !str_eq(report->modules.p[at].name, name))
        at++;
    if (at == report->modules.n)
        vec_push(&report->modules, (ModuleCounts){.name = name});
    report->modules.p[at].counts[rule]++;
    report->total++;
    if (report->quiet)
        return;
    printf("%s:%d: %s: ", source->path, line, rule_names[rule]);
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    putchar('\n');
}

/**
 * Return the names of the @param lines and of the parameters, for a message.
 * @param doc (const Doc*)
 * @param function (const Function*)
 * @return (Str) in the arena
 */
static Str describe_params(const Doc* doc, const Function* function) {
    Buf text = {0};
    buf_puts(&text, S("documents ("));
    for (size_t i = 0; i < doc->params.n; i++)
        buf_printf(&text, "%s%.*s", i ? ", " : "", STR_ARG(doc->params.p[i].name));
    buf_puts(&text, S("), takes ("));
    for (size_t i = 0; i < function->params.n; i++)
        buf_printf(&text, "%s%.*s", i ? ", " : "", STR_ARG(function->params.p[i].name));
    buf_putc(&text, ')');
    Str result = arena_str(&g_arena, buf_str(&text));
    buf_free(&text);
    return result;
}

/**
 * Report where the tags of a docblock differ from the signature.
 * @param report (Report*)
 * @param source (const Source*)
 * @param function (const Function*)
 * @param doc (const Doc*)
 * @return (void)
 */
static void check_tags(Report* report, const Source* source, const Function* function,
                       const Doc* doc) {
    int line   = source->tokens.p[function->first].line;
    Str name   = function->name;
    bool names = doc->params.n == function->params.n;
    for (size_t i = 0; names && i < doc->params.n; i++)
        names = str_eq(doc->params.p[i].name, function->params.p[i].name);
    if (!names) {
        Str both = describe_params(doc, function);
        finding(report, source, line, RULE_PARAM, "%.*s %.*s", STR_ARG(name), STR_ARG(both));
    }
    for (size_t i = 0; names && i < doc->params.n; i++) {
        const Param* param = &function->params.p[i];
        if (!same_type(doc->params.p[i].type, param->type))
            finding(report, source, line, RULE_PARAM, "%.*s: @param %.*s is (%.*s), not (%.*s)",
                    STR_ARG(name), STR_ARG(param->name), STR_ARG(param->type),
                    STR_ARG(doc->params.p[i].type));
    }
    if (!doc->has_return)
        finding(report, source, line, RULE_RETURN, "%.*s has no @return line", STR_ARG(name));
    else if (!same_type(doc->result.type, function->return_type))
        finding(report, source, line, RULE_RETURN, "%.*s: @return is (%.*s), not (%.*s)",
                STR_ARG(name), STR_ARG(function->return_type), STR_ARG(doc->result.type));
}

/**
 * Report functions without a complete docblock. Macro entry points need none.
 * @param report (Report*)
 * @param source (const Source*)
 * @return (void)
 */
static void check_docblocks(Report* report, const Source* source) {
    for (size_t i = 0; i < source->functions.n; i++) {
        const Function* function = &source->functions.p[i];
        if (function->kind == FN_MACRO_ENTRY)
            continue;
        Doc doc  = read_doc(source, function);
        int line = source->tokens.p[function->first].line;
        if (!doc.is_docblock) {
            finding(report, source, line, RULE_MISSING, "%.*s has no docblock",
                    STR_ARG(function->name));
            continue;
        }
        if (needs_summary(&doc))
            finding(report, source, line, RULE_TODO, "%.*s has no summary",
                    STR_ARG(function->name));
        check_tags(report, source, function, &doc);
    }
}

/**
 * Report docblocks that are not directly above a declaration.
 * @param report (Report*)
 * @param source (const Source*)
 * @return (void)
 */
static void check_orphans(Report* report, const Source* source) {
    const TokenVec* tokens = &source->tokens;
    size_t next_function   = 0;
    for (int i = 0; i < (int)tokens->n; i++) {
        if (tokens->p[i].kind != TOK_COMMENT || !is_docblock(tokens->p[i].text))
            continue;
        const FunctionVec* functions = &source->functions;
        while (next_function < functions->n && functions->p[next_function].first <= i)
            next_function++;
        bool owned = next_function < functions->n && functions->p[next_function].first == i + 1;
        const Token* next = i + 1 < (int)tokens->n ? &tokens->p[i + 1] : NULL;
        bool attached     = next && next->kind != TOK_COMMENT && !token_is(next, "}") &&
                        next->line - tokens->p[i].last_line <= 1;
        bool misplaced =
            has_tags(tokens->p[i].text) && !owned && next && next->kind != TOK_DIRECTIVE;
        if (!attached || misplaced)
            finding(report, source, tokens->p[i].line, RULE_ORPHAN,
                    "docblock is not directly above a function");
    }
}

/**
 * Report a comment line with an em dash in it. Strings may hold one: they are data.
 * @param report (Report*)
 * @param source (const Source*)
 * @return (void)
 */
static void check_em_dashes(Report* report, const Source* source) {
    for (size_t i = 0; i < source->tokens.n; i++) {
        const Token* token = &source->tokens.p[i];
        if (token->kind != TOK_COMMENT && token->kind != TOK_DIRECTIVE)
            continue;
        ptrdiff_t at = str_find(token->text, S("\xE2\x80\x94"));
        if (at < 0)
            continue;
        int line = token->line;
        for (ptrdiff_t j = 0; j < at; j++)
            line += token->text.p[j] == '\n';
        finding(report, source, line, RULE_EM_DASH, "comment has an em dash");
    }
}

/**
 * Report a header or a macro of one system in the sources of the browser. They belong into the
 * files that docs/PLATFORMS.md names, known by the names below; os.h is for all others.
 * @param report (Report*)
 * @param source (const Source*)
 * @return (void)
 */
static void check_platform(Report* report, const Source* source) {
    static const char* const own[]   = {"os_",     "_win.",    "/win",    "/libc_win",
                                        "_linux.", "_mac.",    "_posix.", "cocoa.",
                                        "objc.h",  "android.", "/linux_", "win32."};
    static const char* const marks[] = {
        "<sys/",      "<unistd.h", "<fcntl.h",  "<signal.h",  "<dirent.h", "<mach",
        "<dispatch/", "<netdb.h",  "<arpa/",    "<netinet/",  "<poll.h",   "<pwd.h",
        "<malloc",    "<spawn.h",  "<windows.", "<winsock",   "<io.h",     "<CoreFoundation",
        "__APPLE__",  "_WIN32",    "__linux__", "__ANDROID__"};
    Str path = str_c(source->path);
    if (!str_starts(path, S("src/")) && !str_starts(path, S("include/")))
        return;
    for (size_t i = 0; i < ARRAY_LEN(own); i++)
        if (str_find(path, str_c(own[i])) >= 0)
            return;
    for (size_t i = 0; i < source->tokens.n; i++) {
        const Token* token = &source->tokens.p[i];
        for (size_t k = 0; token->kind == TOK_DIRECTIVE && k < ARRAY_LEN(marks); k++)
            if (str_find(token->text, str_c(marks[k])) >= 0) {
                finding(report, source, token->line, RULE_PLATFORM,
                        "\"%s\" is for one system; see docs/PLATFORMS.md", marks[k]);
                break;
            }
    }
}

/**
 * Return for every line, counted from 1, whether the formatter is switched off there.
 * @param source (const Source*)
 * @param lines (int)
 * @return (bool*) malloc'd
 */
static bool* unformatted_lines(const Source* source, int lines) {
    bool* off     = xcalloc((size_t)lines + 2, sizeof *off);
    int off_since = 0;
    for (size_t i = 0; i <= source->tokens.n; i++) {
        const Token* token = i < source->tokens.n ? &source->tokens.p[i] : NULL;
        if (token && token->kind != TOK_COMMENT)
            continue;
        if (token && !off_since && str_find(token->text, S("clang-format off")) >= 0)
            off_since = token->line;
        if (off_since && (!token || str_find(token->text, S("clang-format on")) >= 0)) {
            for (int line = off_since; line <= (token ? token->line : lines); line++)
                off[line] = true;
            off_since = 0;
        }
    }
    return off;
}

/**
 * Report lines that are too long. Long string literals and URLs cannot be broken well, and in the
 * tables of other languages the formatter knows how wide the letters are.
 * @param report (Report*)
 * @param source (const Source*)
 * @param off (const bool*) lines the formatter leaves alone
 * @return (void)
 */
static void check_columns(Report* report, const Source* source, const bool* off) {
    Str rest = str_starts(str_c(source->path), S("src/words/")) ? S("") : source->text;
    for (int line = 1; rest.n; line++) {
        ptrdiff_t end = str_find_ch(rest, '\n');
        size_t length = end < 0 ? rest.n : (size_t)end;
        Str text      = str_sub(rest, 0, length);
        rest          = str_sub(rest, MIN(length + 1, rest.n), rest.n);
        if (text.n <= MAX_COLUMNS || off[line])
            continue;
        int columns = columns_of(text);
        bool exempt = str_starts(str_trim(text), S("\"")) || str_find(text, S("://")) >= 0;
        if (columns > MAX_COLUMNS && !exempt)
            finding(report, source, line, RULE_COLUMNS, "%d columns", columns);
    }
}

/**
 * Report lines on which a second statement follows a semicolon.
 * @param report (Report*)
 * @param source (const Source*)
 * @param off (const bool*) lines the formatter leaves alone
 * @return (void)
 */
static void check_statements(Report* report, const Source* source, const bool* off) {
    int parens = 0, reported = 0, ended = 0;
    for (size_t i = 0; i < source->tokens.n; i++) {
        const Token* token = &source->tokens.p[i];
        if (!is_code(token))
            continue;
        bool second = ended == token->line && !token_is(token, "}") && !token_is(token, ";");
        if (second && reported != token->line && !off[token->line]) {
            finding(report, source, token->line, RULE_STATEMENTS, "several statements on one line");
            reported = token->line;
        }
        parens += token_is(token, "(") - token_is(token, ")");
        ended = parens == 0 && token_is(token, ";") ? token->line : 0;
    }
}

/**
 * Read the table of functions that may exceed the limits. Empty when the file does not exist.
 * @return (BaselineVec)
 */
static BaselineVec read_baseline(void) {
    BaselineVec entries = {0};
    Buf text            = {0};
    if (!file_read(BASELINE_PATH, &text))
        return entries;
    TokenVec tokens = scan(buf_str(&text));
    for (size_t i = 0; i + 6 < tokens.n; i++) {
        const Token* row = &tokens.p[i];
        if (row[0].kind != TOK_STRING || row[2].kind != TOK_STRING || row[4].kind != TOK_NUMBER ||
            row[6].kind != TOK_NUMBER)
            continue;
        vec_push(&entries, (BaselineEntry){str_sub(row[0].text, 1, row[0].text.n - 1),
                                           str_sub(row[2].text, 1, row[2].text.n - 1),
                                           atoi(row[4].text.p), atoi(row[6].text.p)});
    }
    return entries;
}

/**
 * Return the limits of a function: the general ones, or its own in the baseline when larger.
 * @param baseline (const BaselineVec*)
 * @param path (const char*)
 * @param name (Str)
 * @return (BaselineEntry)
 */
static BaselineEntry limits_of(const BaselineVec* baseline, const char* path, Str name) {
    BaselineEntry limits = {str_c(path), name, MAX_COMPLEXITY, MAX_LINES};
    for (size_t i = 0; i < baseline->n; i++) {
        const BaselineEntry* entry = &baseline->p[i];
        if (!str_eq(entry->function, name) || !str_eq(entry->file, limits.file))
            continue;
        limits.complexity = MAX(limits.complexity, entry->complexity);
        limits.lines      = MAX(limits.lines, entry->lines);
    }
    return limits;
}

/**
 * Report functions beyond their limits.
 * @param report (Report*)
 * @param source (const Source*)
 * @param baseline (const BaselineVec*)
 * @return (void)
 */
static void check_sizes(Report* report, const Source* source, const BaselineVec* baseline) {
    for (size_t i = 0; i < source->functions.n; i++) {
        const Function* function = &source->functions.p[i];
        if (function->complexity <= MAX_COMPLEXITY && function->lines <= MAX_LINES)
            continue;
        BaselineEntry limits = limits_of(baseline, source->path, function->name);
        int line             = source->tokens.p[function->first].line;
        if (function->complexity > limits.complexity)
            finding(report, source, line, RULE_COMPLEXITY, "%.*s has complexity %d, limit %d",
                    STR_ARG(function->name), function->complexity, limits.complexity);
        if (function->lines > limits.lines)
            finding(report, source, line, RULE_LENGTH, "%.*s has %d lines, limit %d",
                    STR_ARG(function->name), function->lines, limits.lines);
    }
}

/**
 * Write the table of functions that exceed the limits. Without `init` a function gets no more than
 * it had, so new offenders stay findings. Returns the exit status.
 * @param sources (const SourceVec*)
 * @param init (bool)
 * @return (int)
 */
static int run_baseline(const SourceVec* sources, bool init) {
    BaselineVec old = read_baseline();
    Buf out         = {0};
    int kept = 0, refused = 0;
    buf_puts(&out, S("/* lint_baseline.h - functions that may exceed the limits of tools/lint.c. "
                     "Entries only shrink:\n * run `lint baseline` after splitting one. */\n"
                     "#ifndef LINT_BASELINE_H\n#define LINT_BASELINE_H\n\n"
                     "typedef struct LintBaseline {\n    const char *file, *function;\n"
                     "    int complexity, lines;\n} LintBaseline;\n\n// clang-format off\n"
                     "static const LintBaseline lint_baseline[] = {\n"));
    for (size_t i = 0; i < sources->n; i++) {
        const Source* source = &sources->p[i];
        for (size_t j = 0; j < source->functions.n; j++) {
            const Function* function = &source->functions.p[j];
            if (function->complexity <= MAX_COMPLEXITY && function->lines <= MAX_LINES)
                continue;
            BaselineEntry limits = {.complexity = function->complexity, .lines = function->lines};
            if (!init)
                limits = limits_of(&old, source->path, function->name);
            bool grew = function->complexity > limits.complexity || function->lines > limits.lines;
            refused += grew;
            int complexity = MIN(function->complexity, limits.complexity);
            int lines      = MIN(function->lines, limits.lines);
            if (complexity <= MAX_COMPLEXITY && lines <= MAX_LINES)
                continue;
            buf_printf(&out, "    {\"%s\", \"%.*s\", %d, %d},\n", source->path,
                       STR_ARG(function->name), complexity, lines);
            kept++;
        }
    }
    buf_puts(&out, S("    {0},\n};\n// clang-format on\n#endif\n"));
    if (!file_write(BASELINE_PATH, buf_str(&out))) {
        fprintf(stderr, "lint: cannot write %s\n", BASELINE_PATH);
        return 2;
    }
    printf("%s: %d functions (%zu before), %d grew or are new and were not added\n", BASELINE_PATH,
           kept, old.n, refused);
    return refused > 0;
}

#include "lint_words.h"

/**
 * Return the clang-format program: the one in PATH, else Homebrew's.
 * @return (const char*)
 */
static const char* find_clang_format(void) {
    if (system("command -v clang-format >/dev/null 2>&1") == 0)
        return "clang-format";
    const char* homebrew = "/opt/homebrew/opt/llvm/bin/clang-format";
    if (os_exists(homebrew))
        return homebrew;
    fprintf(stderr, "lint: clang-format not found\n");
    exit(2);
}

/**
 * Start clang-format on up to FORMAT_BATCH sources from `from` on. Its output is the result.
 * @param program (const char*)
 * @param sources (const SourceVec*)
 * @param from (size_t)
 * @return (FILE*)
 */
static FILE* start_format(const char* program, const SourceVec* sources, size_t from) {
    Buf command = {0};
    buf_printf(&command, "%s --dry-run -Werror", program);
    for (size_t i = from; i < MIN(from + FORMAT_BATCH, sources->n); i++)
        buf_printf(&command, " '%s'", sources->p[i].path);
    buf_puts(&command, S(" 2>&1"));
    buf_putc(&command, '\0');
    FILE* pipe = popen(command.p, "r");
    if (!pipe)
        panic("cannot start clang-format");
    buf_free(&command);
    return pipe;
}

/**
 * Report, once per file, where clang-format disagrees with the source.
 * @param report (Report*)
 * @param sources (const SourceVec*)
 * @return (void)
 */
static void check_format(Report* report, const SourceVec* sources) {
    const char* program   = find_clang_format();
    const Source* current = NULL;
    for (size_t from = 0; from < sources->n; from += FORMAT_JOBS * FORMAT_BATCH) {
        FILE* pipes[FORMAT_JOBS] = {0};
        for (size_t i = 0; i < FORMAT_JOBS && from + i * FORMAT_BATCH < sources->n; i++)
            pipes[i] = start_format(program, sources, from + i * FORMAT_BATCH);
        for (size_t i = 0; i < FORMAT_JOBS && pipes[i]; i++) {
            char line[1024];
            bool explained = false;
            while (fgets(line, sizeof line, pipes[i])) {
                char* message = strstr(line, ": error: ");
                char* colon   = strchr(line, ':');
                if (!message || !colon)
                    continue;
                Str path = str_n(line, (size_t)(colon - line));
                size_t j = from + i * FORMAT_BATCH;
                while (j < sources->n && !str_eq(path, str_c(sources->p[j].path)))
                    j++;
                explained = true;
                if (j == sources->n || current == &sources->p[j])
                    continue;
                current = &sources->p[j];
                finding(report, current, atoi(colon + 1), RULE_FORMAT, "not clang-formatted");
            }
            if (pclose(pipes[i]) != 0 && !explained)
                panic("clang-format failed");
        }
    }
}

/**
 * Print how many findings each module has under each rule.
 * @param report (const Report*)
 * @return (void)
 */
static void print_summary(const Report* report) {
    printf("%-14s", "module");
    for (int rule = 0; rule < RULE_COUNT; rule++)
        printf(" %10s", rule_names[rule]);
    putchar('\n');
    ModuleCounts total = {.name = S("total")};
    for (size_t i = 0; i <= report->modules.n; i++) {
        const ModuleCounts* row = i < report->modules.n ? &report->modules.p[i] : &total;
        printf("%-14.*s", STR_ARG(row->name));
        for (int rule = 0; rule < RULE_COUNT; rule++) {
            printf(" %10d", row->counts[rule]);
            if (row != &total)
                total.counts[rule] += row->counts[rule];
        }
        putchar('\n');
    }
}

/**
 * Print how many functions there are and how many of them are documented or beyond the limits.
 * @param sources (const SourceVec*)
 * @return (void)
 */
static void print_totals(const SourceVec* sources) {
    int functions = 0, entries = 0, documented = 0, todo = 0, complex = 0, lengthy = 0;
    for (size_t i = 0; i < sources->n; i++) {
        const Source* source = &sources->p[i];
        for (size_t j = 0; j < source->functions.n; j++) {
            const Function* function = &source->functions.p[j];
            if (function->kind == FN_PROTOTYPE)
                continue;
            complex += function->complexity > MAX_COMPLEXITY;
            lengthy += function->lines > MAX_LINES;
            entries += function->kind == FN_MACRO_ENTRY;
            if (function->kind == FN_MACRO_ENTRY)
                continue;
            Doc doc = read_doc(source, function);
            functions++;
            todo += doc.is_docblock && needs_summary(&doc);
            documented += doc.is_docblock && !needs_summary(&doc);
        }
    }
    printf("%zu files, %d functions: %d documented, %d TODO, %d without docblock; %d macro entry "
           "points\nbeyond the general limits: %d over complexity %d, %d over %d lines\n",
           sources->n, functions, documented, todo, functions - documented - todo, entries, complex,
           MAX_COMPLEXITY, lengthy, MAX_LINES);
}

/**
 * Apply every rule. Returns the exit status.
 * @param sources (const SourceVec*)
 * @param summary (bool) print counts in place of the findings
 * @param format (bool) also run clang-format
 * @return (int)
 */
static int run_check(const SourceVec* sources, bool summary, bool format) {
    Report report        = {.quiet = summary};
    BaselineVec baseline = read_baseline();

    const SourceVec tables = load_sources(1, (char*[]){"src/words"});
    const Texts texts      = read_texts(&tables);
    for (size_t i = 0; i < sources->n; i++) {
        const Source* source = &sources->p[i];
        int lines            = 1;
        for (size_t j = 0; j < source->text.n; j++)
            lines += source->text.p[j] == '\n';
        bool* off = unformatted_lines(source, lines);
        check_docblocks(&report, source);
        check_orphans(&report, source);
        check_em_dashes(&report, source);
        check_platform(&report, source);
        check_words(&report, source, &texts);
        check_columns(&report, source, off);
        check_statements(&report, source, off);
        check_sizes(&report, source, &baseline);
        free(off);
    }
    if (format)
        check_format(&report, sources);
    if (summary) {
        print_summary(&report);
        print_totals(sources);
    }
    fflush(stdout);
    if (report.total)
        fprintf(stderr, "lint: %d findings\n", report.total);
    return report.total > 0;
}

/**
 * Tell whether two sources have the same tokens apart from comments.
 * @param before (Str)
 * @param after (Str)
 * @return (bool)
 */
static bool same_code(Str before, Str after) {
    TokenVec a = scan(before), b = scan(after);
    size_t i = 0, j = 0;
    bool same = true;
    while (same) {
        while (i < a.n && a.p[i].kind == TOK_COMMENT)
            i++;
        while (j < b.n && b.p[j].kind == TOK_COMMENT)
            j++;
        if (i == a.n || j == b.n)
            break;
        same = a.p[i].kind == b.p[j].kind && str_eq(a.p[i++].text, b.p[j++].text);
    }
    same = same && i == a.n && j == b.n;
    vec_free(&a);
    vec_free(&b);
    return same;
}

/**
 * Rewrite the docblocks of a source and store the file when that changed it. Panics rather than
 * write a file whose code would differ.
 * @param source (const Source*)
 * @param only_new (bool) leave functions alone that apply has no summary for
 * @return (bool) whether the file changed
 */
static bool rewrite_docblocks(const Source* source, bool only_new) {
    Buf out      = {0};
    size_t taken = 0;
    for (size_t i = 0; i < source->functions.n; i++) {
        const Function* function = &source->functions.p[i];
        if (function->kind != FN_DEFINITION || (only_new && !function->new_summary.n))
            continue;
        const Token* tokens = source->tokens.p;
        size_t declaration  = (size_t)(tokens[function->first].text.p - source->text.p);
        size_t start        = declaration;
        if (function->comment_first >= 0)
            start = (size_t)(tokens[function->comment_first].text.p - source->text.p);
        buf_puts(&out, str_sub(source->text, taken, start));
        while (out.n && out.p[out.n - 1] == ' ')
            out.n--;
        if (out.n && out.p[out.n - 1] != '\n')
            buf_putc(&out, '\n');
        Doc doc = read_doc(source, function);
        put_docblock(&out, function, &doc);
        taken = declaration;
    }
    buf_puts(&out, str_sub(source->text, taken, source->text.n));
    bool changed = !str_eq(buf_str(&out), source->text);
    if (changed && !same_code(source->text, buf_str(&out)))
        panic("%s: a docblock would change the code; file left alone", source->path);
    if (changed && !file_write(source->path, buf_str(&out)))
        panic("cannot write %s", source->path);
    buf_free(&out);
    return changed;
}

/**
 * Insert or repair the docblocks of all functions. Returns the exit status.
 * @param sources (const SourceVec*)
 * @return (int)
 */
static int run_skeleton(const SourceVec* sources) {
    int changed = 0;
    for (size_t i = 0; i < sources->n; i++)
        changed += rewrite_docblocks(&sources->p[i], false);
    printf("%d of %zu files changed\n", changed, sources->n);
    return 0;
}

/**
 * Tell whether it is a definition whose summary is not written yet.
 * @param source (const Source*)
 * @param function (const Function*)
 * @return (bool)
 */
static bool is_todo(const Source* source, const Function* function) {
    if (function->kind != FN_DEFINITION)
        return false;
    Doc doc = read_doc(source, function);
    return !doc.is_docblock || needs_summary(&doc);
}

/**
 * Print the functions that need a summary, tab separated. Returns the exit status.
 * @param sources (const SourceVec*)
 * @return (int)
 */
static int run_list(const SourceVec* sources) {
    for (size_t i = 0; i < sources->n; i++) {
        const Source* source = &sources->p[i];
        for (size_t j = 0; j < source->functions.n; j++) {
            const Function* function = &source->functions.p[j];
            if (is_todo(source, function))
                printf("%s\t%.*s\t%.*s\n", source->path, STR_ARG(function->name),
                       STR_ARG(function->signature));
        }
    }
    return 0;
}

typedef struct SummaryLine {
    Str file;
    Str name, text;
} SummaryLine;

/**
 * Split a line of the form [file TAB] name TAB summary. The text is empty when a part is missing.
 * @param line (Str)
 * @return (SummaryLine)
 */
static SummaryLine parse_summary_line(Str line) {
    SummaryLine result = {0};
    ptrdiff_t tab      = str_find_ch(line, '\t');
    if (tab < 0)
        return (SummaryLine){.name = line};
    result.name = str_trim(str_sub(line, 0, (size_t)tab));
    result.text = str_trim(str_sub(line, (size_t)tab, line.n));
    tab         = str_find_ch(result.text, '\t');
    if (tab < 0 || !(str_ends(result.name, S(".c")) || str_ends(result.name, S(".h"))))
        return result;
    Str rest    = result.text;
    result.file = result.name;
    result.name = str_trim(str_sub(rest, 0, (size_t)tab));
    result.text = str_trim(str_sub(rest, (size_t)tab, rest.n));
    return result;
}

/**
 * Return how many files hold a definition the line could mean, and give those definitions its text
 * when `assign` is set.
 * @param sources (SourceVec*)
 * @param line (const SummaryLine*)
 * @param todo_only (bool) consider only functions that lack a summary
 * @param assign (bool)
 * @return (int)
 */
static int match_summary(SourceVec* sources, const SummaryLine* line, bool todo_only, bool assign) {
    int files = 0;
    for (size_t i = 0; i < sources->n; i++) {
        Source* source = &sources->p[i];
        if (line->file.n && !str_eq(line->file, str_c(source->path)))
            continue;
        bool found = false;
        for (size_t j = 0; j < source->functions.n; j++) {
            Function* function = &source->functions.p[j];
            if (function->kind != FN_DEFINITION || !str_eq(function->name, line->name) ||
                (todo_only && !is_todo(source, function)))
                continue;
            found = true;
            if (assign)
                function->new_summary = line->text;
        }
        files += found;
    }
    return files;
}

/**
 * Give a summary to the function it names. When the name occurs in several files, the one file that
 * still lacks a summary for it is meant. False, with a message, when no single file is meant.
 * @param sources (SourceVec*)
 * @param line (const SummaryLine*)
 * @return (bool)
 */
static bool assign_summary(SourceVec* sources, const SummaryLine* line) {
    const char* problem = "no summary on line";
    if (line->text.n) {
        int files      = match_summary(sources, line, true, false);
        bool todo_only = files > 0;
        if (!files)
            files = match_summary(sources, line, false, false);
        if (files == 1)
            return match_summary(sources, line, todo_only, true);
        problem = files ? "in several files, put the path in front" : "unknown";
    }
    printf("%s: %.*s\n", problem, STR_ARG(line->name));
    return false;
}

/**
 * Put the summaries of a file into the docblocks and report what does not fit. Returns the exit
 * status: 1 when names were unknown or ambiguous, or functions still lack a summary.
 * @param path (const char*)
 * @param sources (SourceVec*)
 * @return (int)
 */
static int run_apply(const char* path, SourceVec* sources) {
    Buf text = {0};
    if (!file_read(path, &text)) {
        fprintf(stderr, "lint: cannot read %s\n", path);
        return 2;
    }
    int applied = 0, bad = 0, missing = 0;
    for (Str rest = buf_str(&text); rest.n;) {
        ptrdiff_t end = str_find_ch(rest, '\n');
        size_t length = end < 0 ? rest.n : (size_t)end;
        Str line      = str_trim(str_sub(rest, 0, length));
        rest          = str_sub(rest, MIN(length + 1, rest.n), rest.n);
        if (!line.n)
            continue;
        SummaryLine entry = parse_summary_line(line);
        bool assigned     = assign_summary(sources, &entry);
        applied += assigned;
        bad += !assigned;
    }
    for (size_t i = 0; i < sources->n; i++) {
        const Source* source = &sources->p[i];
        for (size_t j = 0; j < source->functions.n; j++) {
            const Function* function = &source->functions.p[j];
            if (function->new_summary.n || !is_todo(source, function))
                continue;
            printf("missing: %s\t%.*s\n", source->path, STR_ARG(function->name));
            missing++;
        }
        rewrite_docblocks(source, true);
    }
    printf("%d applied, %d not applied, %d functions still without summary\n", applied, bad,
           missing);
    return bad || missing;
}

/**
 * Remove an option from the arguments.
 * @param count (int*)
 * @param args (char**)
 * @param option (const char*)
 * @return (bool) whether it was there
 */
static bool take_option(int* count, char** args, const char* option) {
    for (int i = 0; i < *count; i++) {
        if (strcmp(args[i], option) != 0)
            continue;
        memmove(&args[i], &args[i + 1], (size_t)(*count - i - 1) * sizeof *args);
        --*count;
        return true;
    }
    return false;
}

typedef enum Mode {
    MODE_CHECK,
    MODE_BASELINE,
    MODE_SKELETON,
    MODE_LIST,
    MODE_APPLY,
    MODE_FILES,
    MODE_COUNT
} Mode;

/**
 * Print how to call the program. Returns the exit status.
 * @return (int)
 */
static int usage(void) {
    fprintf(stderr, "usage: lint [check] [--summary] [--format] [PATH...]\n"
                    "       lint baseline [--init]\n"
                    "       lint skeleton|list|files [PATH...]\n"
                    "       lint apply SUMMARIES [PATH...]\n");
    return 2;
}

/**
 * Print the paths of the sources. Returns the exit status.
 * @param sources (const SourceVec*)
 * @return (int)
 */
static int run_files(const SourceVec* sources) {
    for (size_t i = 0; i < sources->n; i++)
        puts(sources->p[i].path);
    return 0;
}

/**
 * Run the mode named by the first argument; without one, check.
 * @param argc (int)
 * @param argv (char**)
 * @return (int) 0 when clean, 1 with findings, 2 on a usage or file error
 */
int main(int argc, char** argv) {
    static const char* const names[MODE_COUNT] = {"check", "baseline", "skeleton",
                                                  "list",  "apply",    "files"};
    int count                                  = argc - 1;
    char** args                                = argv + 1;
    Mode mode                                  = MODE_CHECK;
    for (int i = 0; argc > 1 && i < MODE_COUNT; i++) {
        if (strcmp(argv[1], names[i]) != 0)
            continue;
        mode = (Mode)i;
        count--;
        args++;
    }
    bool summary = mode == MODE_CHECK && take_option(&count, args, "--summary");
    bool format  = mode == MODE_CHECK && take_option(&count, args, "--format");
    bool init    = mode == MODE_BASELINE && take_option(&count, args, "--init");
    for (int i = 0; i < count; i++)
        if (args[i][0] == '-')
            return usage();
    const char* summaries = NULL;
    if (mode == MODE_APPLY) {
        if (!count)
            return usage();
        summaries = args[0];
        count--;
        args++;
    }
    if (mode == MODE_BASELINE && count)
        return usage();
    SourceVec sources = load_sources(count, args);
    switch (mode) {
    case MODE_BASELINE:
        return run_baseline(&sources, init) | (words_baseline(&sources, init) > 0);
    case MODE_SKELETON:
        return run_skeleton(&sources);
    case MODE_LIST:
        return run_list(&sources);
    case MODE_APPLY:
        return run_apply(summaries, &sources);
    case MODE_FILES:
        return run_files(&sources);
    default:
        return run_check(&sources, summary, format);
    }
}
