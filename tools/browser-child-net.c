#include "net.h"
#include "child_proxy.h"
#include "phonelink.h"
#include "sandbox.h"

/**
 * Do the work the broker started this process for.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    static const SbWork works[] = {{SB_NETWORK, &netwire_protocol, net_serve, NULL},
                                   {SB_PHONE, &phones_protocol, phones_run, phone_talk_ready}};
    return sandbox_child_main(argc, argv, works, ARRAY_LEN(works));
}
