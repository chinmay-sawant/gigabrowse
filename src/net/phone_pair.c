#include "phonelink.h"
#include "os.h"
#include <openssl/crypto.h>
#include <openssl/evp.h>

#define COMMIT "GigaBrowse pairing 1, commitment"
#define SHOWN "GigaBrowse pairing 1, characters"

/**
 * Hash what a step is about.
 * @param label (const char*) what the hash is for; its end counts too
 * @param parts (const u8* const*) of PHONE_PROOF_N bytes each
 * @param n (int)
 * @param out (u8*) PHONE_PROOF_N
 * @return (bool)
 */
static bool digest(const char* label, const u8* const* parts, int n, u8* out) {
    EVP_MD_CTX* m = EVP_MD_CTX_new();
    bool ok       = m && EVP_DigestInit_ex(m, EVP_sha256(), NULL) == 1 &&
                    EVP_DigestUpdate(m, label, strlen(label) + 1) == 1;
    for (int i = 0; ok && i < n; i++)
        ok = EVP_DigestUpdate(m, parts[i], PHONE_PROOF_N) == 1;
    ok = ok && EVP_DigestFinal_ex(m, out, NULL) == 1;
    EVP_MD_CTX_free(m);
    return ok;
}

/**
 * Compute the characters that both sides show: six of 32, without those that look alike.
 * @param p (PhoneProof*)
 * @param parts (const u8* const*) certificate and nonce of whoever began, then of the other
 * @return (bool)
 */
static bool show(PhoneProof* p, const u8* const* parts) {
    static const char letters[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    u8 md[PHONE_PROOF_N];
    if (!digest(SHOWN, parts, 4, md))
        return false;
    const u32 bits = load_be32(md);
    char* to       = p->key;
    for (int i = 0; i < 6; i++) {
        if (i == 3)
            *to++ = ' ';
        *to++ = letters[bits >> (27 - 5 * i) & 31];
    }
    *to   = 0;
    p->at = PROOF_SHOWN;
    return true;
}

/**
 * Prepare to pair with somebody.
 * @param p (PhoneProof*)
 * @param cert (Str) our certificate
 * @param peer (Str) that with which the other side has proven itself in TLS
 * @return (void)
 */
void phone_proof_new(PhoneProof* p, Str cert, Str peer) {
    *p = (PhoneProof){0};
    if (EVP_Digest(cert.p, cert.n, p->mine, NULL, EVP_sha256(), NULL) != 1 ||
        EVP_Digest(peer.p, peer.n, p->peer, NULL, EVP_sha256(), NULL) != 1)
        *p = (PhoneProof){0};
}

/**
 * Overwrite a try, so that nothing that comes later can go on with it.
 * @param p (PhoneProof*)
 * @return (void)
 */
void phone_proof_end(PhoneProof* p) { OPENSSL_cleanse(p, sizeof *p); }

/**
 * Begin: choose a nonce and commit to it.
 * @param p (PhoneProof*) fresh from phone_proof_new
 * @param out (u8[PHONE_PROOF_N])
 * @return (bool)
 */
bool phone_proof_begin(PhoneProof* p, u8 out[PHONE_PROOF_N]) {
    if (p->at != PROOF_NONE || !memcmp(p->mine, p->peer, PHONE_PROOF_N))
        return false;
    os_random(p->nonce, PHONE_PROOF_N);
    p->at = PROOF_BEGUN;
    return digest(COMMIT, (const u8*[]){p->mine, p->peer, p->nonce}, 3, out);
}

/**
 * Take the commitment of the other side; when both have begun, the smaller hash goes on.
 * @param p (PhoneProof*)
 * @param data (Str)
 * @param reply (PhoneStep*)
 * @param out (u8*)
 * @return (bool)
 */
static bool take_commit(PhoneProof* p, Str data, PhoneStep* reply, u8* out) {
    const int order = memcmp(p->mine, p->peer, PHONE_PROOF_N);
    if (!order || p->crossed || (p->at != PROOF_NONE && p->at != PROOF_BEGUN))
        return false;
    if (p->at == PROOF_BEGUN && order < 0)
        return p->crossed = true;
    memcpy(p->commit, data.p, PHONE_PROOF_N);
    os_random(p->nonce, PHONE_PROOF_N);
    memcpy(out, p->nonce, PHONE_PROOF_N);
    p->at  = PROOF_ANSWERED;
    *reply = STEP_ANSWER;
    return true;
}

/**
 * Take the nonce that belongs to the commitment, and check that it does.
 * @param p (PhoneProof*)
 * @param nonce (const u8*)
 * @return (bool)
 */
static bool take_reveal(PhoneProof* p, const u8* nonce) {
    u8 want[PHONE_PROOF_N];
    return digest(COMMIT, (const u8*[]){p->peer, p->mine, nonce}, 3, want) &&
           !CRYPTO_memcmp(want, p->commit, PHONE_PROOF_N) &&
           show(p, (const u8*[]){p->peer, nonce, p->mine, p->nonce});
}

/**
 * Take a step of the other side.
 * @param p (PhoneProof*)
 * @param step (PhoneStep)
 * @param data (Str)
 * @param reply (PhoneStep*) what to send now, or STEP_NONE
 * @param out (u8[PHONE_PROOF_N]) its bytes
 * @return (bool) false: a step that is wrong or not due. Nothing is left of the try
 */
bool phone_proof_take(PhoneProof* p, PhoneStep step, Str data, PhoneStep* reply,
                      u8 out[PHONE_PROOF_N]) {
    const u8* bytes = (const u8*)data.p;
    bool ok         = data.n == (step == STEP_YES ? 0 : PHONE_PROOF_N);
    *reply          = STEP_NONE;
    if (!ok)
        ;
    else if (step == STEP_COMMIT)
        ok = take_commit(p, data, reply, out);
    else if (step == STEP_ANSWER && p->at == PROOF_BEGUN) {
        memcpy(out, p->nonce, PHONE_PROOF_N);
        *reply = STEP_REVEAL;
        ok     = show(p, (const u8*[]){p->mine, p->nonce, p->peer, bytes});
    } else if (step == STEP_REVEAL && p->at == PROOF_ANSWERED)
        ok = take_reveal(p, bytes);
    else
        ok = step == STEP_YES && p->at == PROOF_SHOWN;
    if (!ok) {
        *reply = STEP_NONE;
        phone_proof_end(p);
    }
    return ok;
}
