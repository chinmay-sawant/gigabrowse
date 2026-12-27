#ifndef JS_BYTECODE_H
#define JS_BYTECODE_H
// clang-format off
#define OPS(X) \
    X(NOP, "") X(MOVE, "rr") X(LOADK, "rk") X(LOADI, "ri") X(LOADV, "rn") X(FILLUNDEF, "rn") X(CHECKTDZ, "rk") X(THROWCONST, "k") \
    X(NEWENV, "xrrn") X(COPYENV, "r") X(GETENV, "xrrn") X(GETENVC, "xrrnn") X(PUTENV, "xrnr") X(PUTENVC, "xrnrn") \
    X(GETGLOBAL, "rk") X(TYPEOFGLOBAL, "rk") X(PUTGLOBAL, "rk") X(INITLEX, "rk") X(DECLGLOBALS, "k") X(DELGLOBAL, "rk") X(GLOBALTHIS, "r") \
    X(GETFIELD, "rrk") X(GETLEN, "rrk") X(PUTFIELD, "rrk") X(INITFIELD, "rrk") X(GETELEM, "rrr") X(PUTELEM, "rrr") X(INITELEM, "xrrr") \
    X(SUPERBASE, "rr") X(GETSUPER, "rrrr") X(PUTSUPER, "rrrr") X(DELELEM, "rrr") X(SETPROTO, "rr") X(COPYPROPS, "rrrn") \
    X(GETPRIV, "rrrk") X(PUTPRIV, "rrrk") X(DEFPRIV, "xrrrn") X(PRIVIN, "rrr") X(NEWPRIV, "rk") \
    X(ADD, "rrr") X(SUB, "rrr") X(MUL, "rrr") X(DIV, "rrr") X(MOD, "rrr") X(EXP, "rrr") X(BAND, "rrr") X(BOR, "rrr") X(BXOR, "rrr") \
    X(SHL, "rrr") X(SHR, "rrr") X(USHR, "rrr") X(LT, "rrr") X(LE, "rrr") X(GT, "rrr") X(GE, "rrr") X(EQ, "rrr") X(NE, "rrr") \
    X(SEQ, "rrr") X(SNE, "rrr") X(IN, "rrr") X(INSTANCEOF, "rrr") \
    X(ADDI, "rri") X(SUBI, "rri") X(BANDI, "rri") X(SHLI, "rri") X(SHRI, "rri") X(USHRI, "rri") X(MULI, "rri") X(BORI, "rri") \
    X(NEG, "rr") X(PLUS, "rr") X(NOT, "rr") X(BNOT, "rr") X(INC, "rr") X(DEC, "rr") X(TONUMERIC, "rr") X(TOSTR, "xrr") X(JOIN, "rrn") X(TOKEY, "rrr") \
    X(TYPEOF, "rr") X(REQOBJ, "rk") \
    X(JMP, "j") X(LOOP, "") X(JT, "rj") X(JF, "rj") X(JNULLISH, "rj") X(JNNULLISH, "rj") X(JUNDEF, "rj") X(JNUNDEF, "rj") X(JEMPTY, "rj") \
    X(JLT, "rrj") X(JLE, "rrj") X(JGT, "rrj") X(JGE, "rrj") X(JNLT, "rrj") X(JNLE, "rrj") X(JNGT, "rrj") X(JNGE, "rrj") \
    X(JEQ, "rrj") X(JNE, "rrj") X(JSEQ, "rrj") X(JSNE, "rrj") \
    X(JLTI, "rij") X(JLEI, "rij") X(JGTI, "rij") X(JGEI, "rij") X(JNLTI, "rij") X(JNLEI, "rij") X(JNGTI, "rij") X(JNGEI, "rij") \
    X(JSEQI, "rij") X(JSNEI, "rij") \
    X(CALL, "rrn") X(NEW, "xrrn") X(CALLSPREAD, "rr") X(NEWSPREAD, "xrr") X(EVAL, "rrnrk") X(EVALSPREAD, "rrrk") X(SUPERCTOR, "rr") \
    X(RET, "r") X(RETU, "") X(RETD, "rr") \
    X(CLOSURE, "rrk") X(NEWCLASS, "rrk") X(METHOD, "xrrr") X(SETHOME, "rr") X(SETNAME, "xrr") X(SETFIELDS, "rr") X(RUNFIELDS, "rr") \
    X(NEWOBJ, "rn") X(NEWARR, "rn") X(ARRPUSH, "rr") X(ARRHOLE, "r") X(ARRSPREAD, "rr") X(REGEXP, "rk") X(TEMPLATE, "rk") \
    X(GETITER, "xrr") X(ITERSTEP, "rr") X(ITERREST, "rr") X(FORNEXT, "rrj") X(ITERCLOSE, "xr") X(FORIN, "rr") X(FORINNEXT, "rrj") \
    X(ASYNCNEXT, "rr") X(ITERDONE, "rr") X(ITERRET, "xrr") X(CHECKOBJ, "r") \
    X(ARGS, "xrrn") X(REST, "rn") X(THIS, "r") X(NEWTARGET, "r") X(CALLEE, "r") X(HOME, "r") X(FNENV, "r") \
    X(INITGEN, "") X(YIELD, "rrj") X(AWAIT, "rr") X(YSTARCALL, "rrrr") X(YIELDSTAR, "rrr") \
    X(THROW, "r") X(CATCH, "r") X(THROWERR, "xnn") \
    X(DYNLOOK, "xrrnn") X(GETDYN, "xrrnn") X(PUTDYN, "rrnn") X(WITHOBJ, "rr") \
    X(DECLEVAL, "xrnn") X(MODENV, "r") X(IMPORT, "rrr") X(IMPORTMETA, "r") X(GETIMPORT, "rnn") \
    X(USING, "xrr") X(DISPOSESTEP, "rrj") X(DISPOSEERR, "rrr") X(DEBUGGER, "") X(STOP, "xnnnnn") \
    X(GETMETH, "rrk") X(JSEQV, "rnj") X(JSNEV, "rnj") \
    \
    X(GETFIELD1, "rrn") X(GETFIELD2, "rrn") X(GETMETH1, "rrn") X(GETMETH2, "rrn") X(GETMETH3, "rrn") X(PUTFIELD1, "rrn") X(PUTFIELD2, "rrn")
// clang-format on

typedef enum Op {

#define X(n, f) OP_##n,
    OPS(X)
#undef X
        OP_COUNT
} Op;
_Static_assert(OP_COUNT <= 256, "one byte");

enum { STR_ALWAYS, STR_PIECE, STR_ADDED, JOIN_MAX = 16 };

enum { MD_GET = 1, MD_SET = 2, MD_ENUM = 4, MD_NAME = 8 };

enum { PV_FIELD, PV_METHOD, PV_GET, PV_SET, PV_PUBLIC };

enum { DYN_WITH = 1 };
#endif
