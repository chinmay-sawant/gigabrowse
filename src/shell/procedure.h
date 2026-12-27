#ifndef SHELL_PROCEDURE_H
#define SHELL_PROCEDURE_H
#include "engine.h"

typedef enum { DO_HIDE, DO_STYLE, DO_REMOVE, DO_REMOVE_ATTR, DO_REMOVE_CLASS } ProcedureDo;

typedef struct Procedure Procedure;

Procedure* procedure_new(Str text);
void procedure_free(Procedure* x);
ProcedureDo procedure_does(const Procedure* x, Str* with);
typedef VEC(Element*) Found;
bool procedure_find(Procedure* x, Page* p, Found* out);
#endif
