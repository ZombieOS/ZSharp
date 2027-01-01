#ifndef ZSHARP_HASH_H
#define ZSHARP_HASH_H

#include <stddef.h>
#include <stdint.h>

#define ZSHARP_SHA256_SIZE 32

/* Use zero for the first block, then the previous block's result. */
uint32_t zsharp_crc32_update(uint32_t crc, const unsigned char *data, size_t length);

typedef struct ZSharpSha256 {
    uint32_t state[8];
    uint64_t byte_count;
    unsigned char block[64];
    size_t block_length;
} ZSharpSha256;

void zsharp_sha256_init(ZSharpSha256 *context);
void zsharp_sha256_update(ZSharpSha256 *context, const void *data, size_t length);
void zsharp_sha256_final(ZSharpSha256 *context,
                        unsigned char output[ZSHARP_SHA256_SIZE]);

void zsharp_project_identity(const char *project_id,
                             unsigned char output[ZSHARP_SHA256_SIZE]);
void zsharp_sha256_bytes(const void *data, size_t length,
                        unsigned char output[ZSHARP_SHA256_SIZE]);
int zsharp_sha256_file(const char *path,
                       unsigned char output[ZSHARP_SHA256_SIZE]);
int zsharp_sha256_file_except(const char *path, long skip_offset,
                              size_t skip_length,
                              unsigned char output[ZSHARP_SHA256_SIZE]);
void zsharp_hash_hex(const unsigned char hash[ZSHARP_SHA256_SIZE],
                     char output[ZSHARP_SHA256_SIZE * 2 + 1]);

#endif
