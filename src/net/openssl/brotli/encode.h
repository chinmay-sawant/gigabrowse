#ifndef BROTLI_ENCODE_H
#define BROTLI_ENCODE_H
#include "decode.h"

enum { BROTLI_DEFAULT_QUALITY = 11, BROTLI_DEFAULT_WINDOW = 22 };

typedef enum { BROTLI_MODE_GENERIC, BROTLI_DEFAULT_MODE = BROTLI_MODE_GENERIC } BrotliEncoderMode;

typedef enum {
    BROTLI_OPERATION_PROCESS,
    BROTLI_OPERATION_FLUSH,
    BROTLI_OPERATION_FINISH
} BrotliEncoderOperation;

typedef struct BrotliEncoderState BrotliEncoderState;

#define BrotliEncoderCreateInstance(alloc, free, opaque) ((void)(alloc), (void)(free), NULL)
#define BrotliEncoderDestroyInstance(s) ((void)(s))
#define BrotliEncoderHasMoreOutput(s) ((void)(s), BROTLI_FALSE)
#define BrotliEncoderCompressStream(s, op, in_n, in, out_n, out, total)                            \
    ((void)(s), (void)(in_n), (void)(in), (void)(out_n), (void)(out), BROTLI_FALSE)
#define BrotliEncoderCompress(quality, window, mode, n, in, out_n, out)                            \
    ((void)(n), (void)(in), (void)(out_n), (void)(out), BROTLI_FALSE)
#endif
