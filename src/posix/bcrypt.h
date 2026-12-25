// POSIX stand-in for <bcrypt.h>. Implemented in bcrypt_posix.cpp.
#pragma once
#include "windows.h"

using BCRYPT_ALG_HANDLE = void *;
using BCRYPT_HASH_HANDLE = void *;
using BCRYPT_KEY_HANDLE = void *;

#define BCRYPT_SHA1_ALGORITHM L"SHA1"
#define BCRYPT_SHA256_ALGORITHM L"SHA256"
#define BCRYPT_SHA512_ALGORITHM L"SHA512"
#define BCRYPT_AES_ALGORITHM L"AES"
#define BCRYPT_CHAINING_MODE L"ChainingMode"
#define BCRYPT_CHAIN_MODE_CBC L"ChainingModeCBC"
#define BCRYPT_CHAIN_MODE_ECB L"ChainingModeECB"

extern "C" {
NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *provider, LPCWSTR algorithm, LPCWSTR implementation,
                                     ULONG flags);
NTSTATUS BCryptCloseAlgorithmProvider(BCRYPT_ALG_HANDLE provider, ULONG flags);
NTSTATUS BCryptSetProperty(BCRYPT_ALG_HANDLE provider, LPCWSTR property, PUCHAR value, ULONG size, ULONG flags);
NTSTATUS BCryptGetProperty(BCRYPT_ALG_HANDLE provider, LPCWSTR property, PUCHAR value, ULONG size, ULONG *result,
                           ULONG flags);
NTSTATUS BCryptCreateHash(BCRYPT_ALG_HANDLE provider, BCRYPT_HASH_HANDLE *hash, PUCHAR object, ULONG objectSize,
                          PUCHAR secret, ULONG secretSize, ULONG flags);
NTSTATUS BCryptHashData(BCRYPT_HASH_HANDLE hash, PUCHAR input, ULONG size, ULONG flags);
NTSTATUS BCryptFinishHash(BCRYPT_HASH_HANDLE hash, PUCHAR output, ULONG size, ULONG flags);
NTSTATUS BCryptDestroyHash(BCRYPT_HASH_HANDLE hash);
NTSTATUS BCryptHash(BCRYPT_ALG_HANDLE provider, PUCHAR secret, ULONG secretSize, PUCHAR input, ULONG inputSize,
                    PUCHAR output, ULONG outputSize);
NTSTATUS BCryptGenerateSymmetricKey(BCRYPT_ALG_HANDLE provider, BCRYPT_KEY_HANDLE *key, PUCHAR object,
                                    ULONG objectSize, PUCHAR secret, ULONG secretSize, ULONG flags);
NTSTATUS BCryptDestroyKey(BCRYPT_KEY_HANDLE key);
NTSTATUS BCryptEncrypt(BCRYPT_KEY_HANDLE key, PUCHAR input, ULONG inputSize, void *padding, PUCHAR iv,
                       ULONG ivSize, PUCHAR output, ULONG outputSize, ULONG *written, ULONG flags);
NTSTATUS BCryptDecrypt(BCRYPT_KEY_HANDLE key, PUCHAR input, ULONG inputSize, void *padding, PUCHAR iv,
                       ULONG ivSize, PUCHAR output, ULONG outputSize, ULONG *written, ULONG flags);
}
