// POSIX stand-in for <wincrypt.h>: only the base64 helpers strings.cpp uses.
#pragma once
#include "windows.h"

#define CRYPT_STRING_BASE64 0x00000001u
#define CRYPT_STRING_NOCRLF 0x40000000u

extern "C" {
BOOL CryptBinaryToStringA(const BYTE *binary, DWORD binarySize, DWORD flags, LPSTR text, DWORD *textSize);
BOOL CryptStringToBinaryA(LPCSTR text, DWORD textSize, DWORD flags, BYTE *binary, DWORD *binarySize,
                          DWORD *skip, DWORD *flagsUsed);
}
