#define ED25519_REFHASH
#define ED25519_CUSTOMRNG
#define ED25519_SUFFIX _rollnw

#include <stddef.h>

void ed25519_randombytes_unsafe_rollnw(void* p, size_t len);
void ed25519_randombytes_unsafe_rollnw(void* p, size_t len)
{
    (void)p;
    (void)len;
}

#include "ed25519.c"
