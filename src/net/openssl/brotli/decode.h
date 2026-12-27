#ifndef BROTLI_DECODE_H
#define BROTLI_DECODE_H
#include <stddef.h>
#include <stdint.h>

#define BROTLI_BOOL int
#define BROTLI_TRUE 1
#define BROTLI_FALSE 0

typedef enum {
    BROTLI_DECODER_RESULT_ERROR,
    BROTLI_DECODER_RESULT_SUCCESS,
    BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT,
    BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT
} BrotliDecoderResult;

typedef struct BrotliDecoderState BrotliDecoderState;

BrotliDecoderResult BrotliDecoderDecompress(size_t in_n, const uint8_t* in, size_t* out_n,
                                            uint8_t* out);

#define BrotliDecoderCreateInstance(alloc, free, opaque) ((void)(alloc), (void)(free), NULL)
#define BrotliDecoderDestroyInstance(s) ((void)(s))
#define BrotliDecoderHasMoreOutput(s) ((void)(s), BROTLI_FALSE)
#define BrotliDecoderIsFinished(s) ((void)(s), BROTLI_FALSE)
#define BrotliDecoderGetErrorCode(s) ((void)(s), 0)
#define BrotliDecoderErrorString(code) ((void)(code), "streams are not supported")
#define BrotliDecoderDecompressStream(s, in_n, in, out_n, out, total)                              \
    ((void)(s), (void)(in_n), (void)(in), (void)(out_n), (void)(out), BROTLI_DECODER_RESULT_ERROR)
#endif
