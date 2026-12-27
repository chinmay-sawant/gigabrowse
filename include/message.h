#ifndef MESSAGE_H
#define MESSAGE_H
#include "base.h"

#define MESSAGE_CODE_MOST 12
#define MESSAGE_HOST 256

typedef struct MessageCode {
    char code[MESSAGE_CODE_MOST + 1];
    bool called;
    char host[MESSAGE_HOST], frame[MESSAGE_HOST];
} MessageCode;

bool message_code(Str text, MessageCode* out);
bool message_link(Str text, Str* link);
bool message_code_for(const MessageCode* m, Str at, Str top);
#endif
