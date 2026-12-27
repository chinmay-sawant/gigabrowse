#ifndef SHELL_EDITS_H
#define SHELL_EDITS_H
#include "net.h"

bool replace_split(Str value, Str* pattern, Str* with, Str* flags);
NetSieve edits_for(Str page, Str url, Str dest);
#endif
