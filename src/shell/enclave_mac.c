#include "objc.h"
#include "passkeys.h"
#include <Security/Security.h>
#include <dlfcn.h>
#include <stdio.h>

#define WRAPPED CFSTR("toid")

/**
 * Make an empty dictionary for the Sec functions.
 * @return (CFMutableDictionaryRef)
 */
static CFMutableDictionaryRef dictionary(void) {
    return CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                     &kCFTypeDictionaryValueCallBacks);
}

/**
 * Describe a private key of the Enclave.
 * @return (CFMutableDictionaryRef)
 */
static CFMutableDictionaryRef description(void) {
    const int bits           = 256;
    CFNumberRef size         = CFNumberCreate(NULL, kCFNumberIntType, &bits);
    CFMutableDictionaryRef d = dictionary();
    CFDictionarySetValue(d, kSecAttrKeyType, kSecAttrKeyTypeECSECPrimeRandom);
    CFDictionarySetValue(d, kSecAttrKeySizeInBits, size);
    CFDictionarySetValue(d, kSecAttrTokenID, kSecAttrTokenIDSecureEnclave);
    CFRelease(size);
    return d;
}

/**
 * Log an error and release it.
 * @param what (const char*)
 * @param e (CFErrorRef) or NULL
 * @return (void)
 */
static void complain(const char* what, CFErrorRef e) {
    LOGW("passkeys", "%s: %ld", what, e ? (long)CFErrorGetCode(e) : 0L);
    if (e)
        CFRelease(e);
}

/**
 * Make a key.
 * @param blob (Buf*) the wrapped private half
 * @param xy (u8[64]) the public half
 * @return (bool) false: there is no Enclave, or this is a test
 */
bool enclave_make(Buf* blob, u8 xy[64]) {
    if (!secrets_live())
        return false;
    CFErrorRef e           = NULL;
    SecAccessControlRef ac = SecAccessControlCreateWithFlags(
        NULL, kSecAttrAccessibleWhenUnlockedThisDeviceOnly,
        kSecAccessControlPrivateKeyUsage | kSecAccessControlUserPresence, &e);
    CFMutableDictionaryRef d = description(), own = dictionary();
    CFDictionarySetValue(own, kSecAttrIsPermanent, kCFBooleanFalse);
    if (ac)
        CFDictionarySetValue(own, kSecAttrAccessControl, ac);
    CFDictionarySetValue(d, kSecPrivateKeyAttrs, own);
    SecKeyRef key         = ac ? SecKeyCreateRandomKey(d, &e) : NULL;
    CFDictionaryRef about = key ? SecKeyCopyAttributes(key) : NULL;
    CFTypeRef wrapped     = about ? CFDictionaryGetValue(about, WRAPPED) : NULL;
    SecKeyRef half        = key ? SecKeyCopyPublicKey(key) : NULL;
    CFDataRef point       = half ? SecKeyCopyExternalRepresentation(half, NULL) : NULL;
    const bool ok         = wrapped && CFGetTypeID(wrapped) == CFDataGetTypeID() && point &&
                    CFDataGetLength(point) == 65;
    if (ok) {
        buf_put(blob, CFDataGetBytePtr(wrapped), (size_t)CFDataGetLength(wrapped));
        memcpy(xy, CFDataGetBytePtr(point) + 1, 64);
    } else
        complain("no key from the Secure Enclave", e);
    const CFTypeRef all[] = {ac, d, own, key, about, half, point};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        if (all[i])
            CFRelease(all[i]);
    return ok;
}

/**
 * Sign a digest, once the user has proven to be the owner of the Mac.
 * @param blob (Str) what enclave_make gave
 * @param digest (const u8[32])
 * @param why (const char*) goes on after "GigaBrowse is trying to"
 * @param sig (Buf*)
 * @return (bool)
 */
bool enclave_sign(Str blob, const u8 digest[32], const char* why, Buf* sig) {
    if (!secrets_live())
        return false;
    void* pool = objc_autoreleasePoolPush();
    dlopen("/System/Library/Frameworks/LocalAuthentication.framework/LocalAuthentication",
           RTLD_LAZY);
    id context = NEW("LAContext");
    MSG(void, context,
        "setLocalizedReason:", MSG(id, CLS("NSString"), "stringWithUTF8String:", why));
    CFMutableDictionaryRef d = description();
    CFDataRef wrapped        = CFDataCreate(NULL, (const u8*)blob.p, (CFIndex)blob.n);
    CFDataRef none           = CFDataCreate(NULL, NULL, 0);
    CFDataRef hash           = CFDataCreate(NULL, digest, 32);
    CFDictionarySetValue(d, kSecAttrKeyClass, kSecAttrKeyClassPrivate);
    CFDictionarySetValue(d, WRAPPED, wrapped);
    if (context)
        CFDictionarySetValue(d, kSecUseAuthenticationContext, context);
    CFErrorRef e            = NULL;
    SecKeyRef key           = SecKeyCreateWithData(none, d, &e);
    __block CFDataRef made  = NULL;
    __block CFErrorRef fail = NULL;
    __block int is          = -1;
    if (key) {
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
          CFErrorRef wrong = NULL;
          CFDataRef got = SecKeyCreateSignature(key, kSecKeyAlgorithmECDSASignatureDigestX962SHA256,
                                                hash, &wrong);
          dispatch_async(dispatch_get_main_queue(), ^{
            made = got;
            fail = wrong;
            is   = got != NULL;
          });
        });
        secret_await(&is);
    }
    if (made)
        buf_put(sig, CFDataGetBytePtr(made), (size_t)CFDataGetLength(made));
    else
        complain("no signature from the Secure Enclave", key ? fail : e);
    const CFTypeRef all[] = {d, wrapped, none, hash, key, made};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        if (all[i])
            CFRelease(all[i]);
    MSG(void, context, "release");
    objc_autoreleasePoolPop(pool);
    plat_wake();
    return is > 0;
}
