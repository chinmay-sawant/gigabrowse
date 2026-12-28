#include "sandbox.h"

/**
 * Do the work the broker started this process for.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    static const SbWork works[] = {{SB_DECODER, &decoder_protocol, decoder_run, NULL},
                                   {SB_MEDIA, &demuxer_protocol, demuxer_run, NULL},
                                   {SB_PDF, &pdffile_protocol, pdffile_run, pdffile_before},
                                   {SB_VIDEO, &decoder_protocol, decoder_run, NULL},
                                   {SB_PAC, &pac_protocol, pac_run, pac_before}};
    return sandbox_child_main(argc, argv, works, ARRAY_LEN(works));
}
