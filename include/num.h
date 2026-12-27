#ifndef NUM_H
#define NUM_H
#include "base.h"
#define NUM_BUF 1100
int num_to_str(f64 v, int radix, char* out);
int num_to_fixed(f64 v, int digits, char* out);
int num_to_exponential(f64 v, int digits, char* out);
int num_to_precision(f64 v, int prec, char* out);
f64 num_parse(const char* p, size_t n, bool allow_inf, size_t* used);
f64 num_parse_radix(const char* p, size_t n, int radix, size_t* used);
#endif
