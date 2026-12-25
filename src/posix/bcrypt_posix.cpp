// POSIX implementation of the BCrypt subset the engine uses: SHA-1, SHA-256,
// SHA-512 and AES-256 in ECB and CBC mode, without padding (BGT pads itself).
// Everything here is self-contained so the binary needs nothing but libc/libm.
#include "bcrypt.h"

#include <cstring>
#include <string>
#include <vector>

namespace {

// ------------------------------------------------------------------- SHA-1
struct Sha1 {
    std::uint32_t state[5]{0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    std::uint64_t length = 0;
    unsigned char block[64]{};
    std::size_t used = 0;

    static std::uint32_t rotate(std::uint32_t value, int bits) {
        return (value << bits) | (value >> (32 - bits));
    }
    void transform(const unsigned char *data) {
        std::uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (std::uint32_t(data[i * 4]) << 24) | (std::uint32_t(data[i * 4 + 1]) << 16) |
                   (std::uint32_t(data[i * 4 + 2]) << 8) | std::uint32_t(data[i * 4 + 3]);
        for (int i = 16; i < 80; ++i)
            w[i] = rotate(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        std::uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f, k;
            if (i < 20) {
                f = (b & c) | (~b & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            std::uint32_t temp = rotate(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotate(b, 30);
            b = a;
            a = temp;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
    }
    void update(const unsigned char *data, std::size_t size) {
        length += size;
        while (size) {
            auto take = std::min<std::size_t>(64 - used, size);
            std::memcpy(block + used, data, take);
            used += take;
            data += take;
            size -= take;
            if (used == 64) {
                transform(block);
                used = 0;
            }
        }
    }
    std::string finish() {
        std::uint64_t bits = length * 8;
        unsigned char pad = 0x80;
        update(&pad, 1);
        unsigned char zero = 0;
        while (used != 56)
            update(&zero, 1);
        unsigned char tail[8];
        for (int i = 0; i < 8; ++i)
            tail[i] = static_cast<unsigned char>(bits >> (56 - i * 8));
        update(tail, 8);
        std::string result(20, '\0');
        for (int i = 0; i < 5; ++i) {
            result[i * 4] = static_cast<char>(state[i] >> 24);
            result[i * 4 + 1] = static_cast<char>(state[i] >> 16);
            result[i * 4 + 2] = static_cast<char>(state[i] >> 8);
            result[i * 4 + 3] = static_cast<char>(state[i]);
        }
        return result;
    }
};

// ----------------------------------------------------------------- SHA-256
struct Sha256 {
    std::uint32_t state[8]{0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                           0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    std::uint64_t length = 0;
    unsigned char block[64]{};
    std::size_t used = 0;

    static const std::uint32_t *table() {
        static const std::uint32_t k[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
        return k;
    }
    static std::uint32_t rotate(std::uint32_t value, int bits) {
        return (value >> bits) | (value << (32 - bits));
    }
    void transform(const unsigned char *data) {
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (std::uint32_t(data[i * 4]) << 24) | (std::uint32_t(data[i * 4 + 1]) << 16) |
                   (std::uint32_t(data[i * 4 + 2]) << 8) | std::uint32_t(data[i * 4 + 3]);
        for (int i = 16; i < 64; ++i) {
            auto s0 = rotate(w[i - 15], 7) ^ rotate(w[i - 15], 18) ^ (w[i - 15] >> 3);
            auto s1 = rotate(w[i - 2], 17) ^ rotate(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        std::uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
        for (int i = 0; i < 64; ++i) {
            auto s1 = rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25);
            auto ch = (e & f) ^ (~e & g);
            auto temp1 = h + s1 + ch + table()[i] + w[i];
            auto s0 = rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22);
            auto maj = (a & b) ^ (a & c) ^ (b & c);
            auto temp2 = s0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
        state[5] += f;
        state[6] += g;
        state[7] += h;
    }
    void update(const unsigned char *data, std::size_t size) {
        length += size;
        while (size) {
            auto take = std::min<std::size_t>(64 - used, size);
            std::memcpy(block + used, data, take);
            used += take;
            data += take;
            size -= take;
            if (used == 64) {
                transform(block);
                used = 0;
            }
        }
    }
    std::string finish() {
        std::uint64_t bits = length * 8;
        unsigned char pad = 0x80;
        update(&pad, 1);
        unsigned char zero = 0;
        while (used != 56)
            update(&zero, 1);
        unsigned char tail[8];
        for (int i = 0; i < 8; ++i)
            tail[i] = static_cast<unsigned char>(bits >> (56 - i * 8));
        update(tail, 8);
        std::string result(32, '\0');
        for (int i = 0; i < 8; ++i) {
            result[i * 4] = static_cast<char>(state[i] >> 24);
            result[i * 4 + 1] = static_cast<char>(state[i] >> 16);
            result[i * 4 + 2] = static_cast<char>(state[i] >> 8);
            result[i * 4 + 3] = static_cast<char>(state[i]);
        }
        return result;
    }
};

// ----------------------------------------------------------------- SHA-512
struct Sha512 {
    std::uint64_t state[8]{0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull,
                           0xa54ff53a5f1d36f1ull, 0x510e527fade682d1ull, 0x9b05688c2b3e6c1full,
                           0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull};
    std::uint64_t length = 0;
    unsigned char block[128]{};
    std::size_t used = 0;

    static const std::uint64_t *table() {
        static const std::uint64_t k[80] = {
            0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull,
            0x3956c25bf348b538ull, 0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull,
            0xd807aa98a3030242ull, 0x12835b0145706fbeull, 0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull,
            0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull, 0xc19bf174cf692694ull,
            0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
            0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull,
            0x983e5152ee66dfabull, 0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull,
            0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull, 0x06ca6351e003826full, 0x142929670a0e6e70ull,
            0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull, 0x53380d139d95b3dfull,
            0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
            0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull,
            0xd192e819d6ef5218ull, 0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull,
            0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull, 0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull,
            0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull, 0x682e6ff3d6b2b8a3ull,
            0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
            0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull,
            0xca273eceea26619cull, 0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull,
            0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull, 0x113f9804bef90daeull, 0x1b710b35131c471bull,
            0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull, 0x431d67c49c100d4cull,
            0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull};
        return k;
    }
    static std::uint64_t rotate(std::uint64_t value, int bits) {
        return (value >> bits) | (value << (64 - bits));
    }
    void transform(const unsigned char *data) {
        std::uint64_t w[80];
        for (int i = 0; i < 16; ++i) {
            std::uint64_t value = 0;
            for (int j = 0; j < 8; ++j)
                value = (value << 8) | data[i * 8 + j];
            w[i] = value;
        }
        for (int i = 16; i < 80; ++i) {
            auto s0 = rotate(w[i - 15], 1) ^ rotate(w[i - 15], 8) ^ (w[i - 15] >> 7);
            auto s1 = rotate(w[i - 2], 19) ^ rotate(w[i - 2], 61) ^ (w[i - 2] >> 6);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint64_t a = state[0], b = state[1], c = state[2], d = state[3];
        std::uint64_t e = state[4], f = state[5], g = state[6], h = state[7];
        for (int i = 0; i < 80; ++i) {
            auto s1 = rotate(e, 14) ^ rotate(e, 18) ^ rotate(e, 41);
            auto ch = (e & f) ^ (~e & g);
            auto temp1 = h + s1 + ch + table()[i] + w[i];
            auto s0 = rotate(a, 28) ^ rotate(a, 34) ^ rotate(a, 39);
            auto maj = (a & b) ^ (a & c) ^ (b & c);
            auto temp2 = s0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
        state[5] += f;
        state[6] += g;
        state[7] += h;
    }
    void update(const unsigned char *data, std::size_t size) {
        length += size;
        while (size) {
            auto take = std::min<std::size_t>(128 - used, size);
            std::memcpy(block + used, data, take);
            used += take;
            data += take;
            size -= take;
            if (used == 128) {
                transform(block);
                used = 0;
            }
        }
    }
    std::string finish() {
        std::uint64_t bits = length * 8;
        unsigned char pad = 0x80;
        update(&pad, 1);
        unsigned char zero = 0;
        while (used != 112)
            update(&zero, 1);
        unsigned char tail[16]{};
        for (int i = 0; i < 8; ++i)
            tail[15 - i] = static_cast<unsigned char>(bits >> (i * 8));
        update(tail, 16);
        std::string result(64, '\0');
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 8; ++j)
                result[i * 8 + j] = static_cast<char>(state[i] >> (56 - j * 8));
        return result;
    }
};

// --------------------------------------------------------------------- AES
struct Aes {
    static const unsigned char *sbox() {
        static unsigned char table[256];
        static bool ready = false;
        if (!ready) {
            // generate the S-box from the multiplicative inverse in GF(2^8)
            unsigned char p = 1, q = 1;
            do {
                p = static_cast<unsigned char>(p ^ (p << 1) ^ ((p & 0x80) ? 0x1B : 0));
                q = static_cast<unsigned char>(q ^ (q << 1));
                q = static_cast<unsigned char>(q ^ (q << 2));
                q = static_cast<unsigned char>(q ^ (q << 4));
                if (q & 0x80)
                    q = static_cast<unsigned char>(q ^ 0x09);
                unsigned char value = static_cast<unsigned char>(q ^ (q << 1) ^ (q << 2) ^ (q << 3) ^ (q << 4));
                table[p] = static_cast<unsigned char>(value ^ 0x63);
            } while (p != 1);
            table[0] = 0x63;
            ready = true;
        }
        return table;
    }
    static const unsigned char *invSbox() {
        static unsigned char table[256];
        static bool ready = false;
        if (!ready) {
            auto *forward = sbox();
            for (int i = 0; i < 256; ++i)
                table[forward[i]] = static_cast<unsigned char>(i);
            ready = true;
        }
        return table;
    }
    static unsigned char multiply(unsigned char a, unsigned char b) {
        unsigned char result = 0;
        while (b) {
            if (b & 1)
                result ^= a;
            unsigned char high = static_cast<unsigned char>(a & 0x80);
            a = static_cast<unsigned char>(a << 1);
            if (high)
                a ^= 0x1B;
            b = static_cast<unsigned char>(b >> 1);
        }
        return result;
    }
    unsigned char roundKeys[15 * 16]{};

    explicit Aes(const unsigned char *key) { expand(key); }
    void expand(const unsigned char *key) {
        std::memcpy(roundKeys, key, 32);
        unsigned char temp[4];
        unsigned char rcon = 1;
        int total = 60; // 4 * (14 + 1) words for AES-256
        for (int i = 8; i < total; ++i) {
            std::memcpy(temp, roundKeys + (i - 1) * 4, 4);
            if (i % 8 == 0) {
                unsigned char first = temp[0];
                temp[0] = static_cast<unsigned char>(sbox()[temp[1]] ^ rcon);
                temp[1] = sbox()[temp[2]];
                temp[2] = sbox()[temp[3]];
                temp[3] = sbox()[first];
                rcon = multiply(rcon, 2);
            } else if (i % 8 == 4) {
                for (int j = 0; j < 4; ++j)
                    temp[j] = sbox()[temp[j]];
            }
            for (int j = 0; j < 4; ++j)
                roundKeys[i * 4 + j] = static_cast<unsigned char>(roundKeys[(i - 8) * 4 + j] ^ temp[j]);
        }
    }
    void addRoundKey(unsigned char *state, int round) const {
        for (int i = 0; i < 16; ++i)
            state[i] ^= roundKeys[round * 16 + i];
    }
    void encryptBlock(unsigned char *state) const {
        addRoundKey(state, 0);
        for (int round = 1; round <= 14; ++round) {
            for (int i = 0; i < 16; ++i)
                state[i] = sbox()[state[i]];
            unsigned char copy[16];
            std::memcpy(copy, state, 16);
            // ShiftRows (state is column-major: index = row + 4 * column)
            for (int row = 1; row < 4; ++row)
                for (int column = 0; column < 4; ++column)
                    state[row + 4 * column] = copy[row + 4 * ((column + row) % 4)];
            if (round != 14) {
                for (int column = 0; column < 4; ++column) {
                    auto *c = state + 4 * column;
                    unsigned char a0 = c[0], a1 = c[1], a2 = c[2], a3 = c[3];
                    c[0] = static_cast<unsigned char>(multiply(a0, 2) ^ multiply(a1, 3) ^ a2 ^ a3);
                    c[1] = static_cast<unsigned char>(a0 ^ multiply(a1, 2) ^ multiply(a2, 3) ^ a3);
                    c[2] = static_cast<unsigned char>(a0 ^ a1 ^ multiply(a2, 2) ^ multiply(a3, 3));
                    c[3] = static_cast<unsigned char>(multiply(a0, 3) ^ a1 ^ a2 ^ multiply(a3, 2));
                }
            }
            addRoundKey(state, round);
        }
    }
    void decryptBlock(unsigned char *state) const {
        addRoundKey(state, 14);
        for (int round = 13; round >= 0; --round) {
            unsigned char copy[16];
            std::memcpy(copy, state, 16);
            for (int row = 1; row < 4; ++row)
                for (int column = 0; column < 4; ++column)
                    state[row + 4 * ((column + row) % 4)] = copy[row + 4 * column];
            for (int i = 0; i < 16; ++i)
                state[i] = invSbox()[state[i]];
            addRoundKey(state, round);
            if (round != 0) {
                for (int column = 0; column < 4; ++column) {
                    auto *c = state + 4 * column;
                    unsigned char a0 = c[0], a1 = c[1], a2 = c[2], a3 = c[3];
                    c[0] = static_cast<unsigned char>(multiply(a0, 14) ^ multiply(a1, 11) ^ multiply(a2, 13) ^
                                                      multiply(a3, 9));
                    c[1] = static_cast<unsigned char>(multiply(a0, 9) ^ multiply(a1, 14) ^ multiply(a2, 11) ^
                                                      multiply(a3, 13));
                    c[2] = static_cast<unsigned char>(multiply(a0, 13) ^ multiply(a1, 9) ^ multiply(a2, 14) ^
                                                      multiply(a3, 11));
                    c[3] = static_cast<unsigned char>(multiply(a0, 11) ^ multiply(a1, 13) ^ multiply(a2, 9) ^
                                                      multiply(a3, 14));
                }
            }
        }
    }
};

struct Provider {
    std::string algorithm;
    bool cbc = true;
};

struct HashState {
    Provider *provider = nullptr;
    std::string buffer;
};

struct KeyState {
    unsigned char key[32]{};
    bool cbc = true;
};

std::string computeHash(const std::string &algorithm, const std::string &data) {
    if (algorithm == "SHA1") {
        Sha1 state;
        state.update(reinterpret_cast<const unsigned char *>(data.data()), data.size());
        return state.finish();
    }
    if (algorithm == "SHA512") {
        Sha512 state;
        state.update(reinterpret_cast<const unsigned char *>(data.data()), data.size());
        return state.finish();
    }
    Sha256 state;
    state.update(reinterpret_cast<const unsigned char *>(data.data()), data.size());
    return state.finish();
}

} // namespace

extern "C" {

NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *provider, LPCWSTR algorithm, LPCWSTR implementation,
                                     ULONG flags) {
    (void)implementation;
    (void)flags;
    if (!provider || !algorithm)
        return -1;
    auto *value = new Provider;
    for (const wchar_t *at = algorithm; *at; ++at)
        value->algorithm.push_back(static_cast<char>(*at));
    *provider = value;
    return 0;
}

NTSTATUS BCryptCloseAlgorithmProvider(BCRYPT_ALG_HANDLE provider, ULONG flags) {
    (void)flags;
    delete static_cast<Provider *>(provider);
    return 0;
}

NTSTATUS BCryptSetProperty(BCRYPT_ALG_HANDLE provider, LPCWSTR property, PUCHAR value, ULONG size, ULONG flags) {
    (void)flags;
    auto *state = static_cast<Provider *>(provider);
    if (!state || !property || !value)
        return -1;
    std::string text;
    auto *wide = reinterpret_cast<const wchar_t *>(value);
    for (ULONG i = 0; i < size / sizeof(wchar_t) && wide[i]; ++i)
        text.push_back(static_cast<char>(wide[i]));
    if (text == "ChainingModeCBC")
        state->cbc = true;
    else if (text == "ChainingModeECB")
        state->cbc = false;
    return 0;
}

NTSTATUS BCryptGetProperty(BCRYPT_ALG_HANDLE provider, LPCWSTR property, PUCHAR value, ULONG size, ULONG *result,
                           ULONG flags) {
    (void)provider;
    (void)property;
    (void)value;
    (void)size;
    (void)flags;
    if (result)
        *result = 0;
    return 0;
}

NTSTATUS BCryptCreateHash(BCRYPT_ALG_HANDLE provider, BCRYPT_HASH_HANDLE *hash, PUCHAR object, ULONG objectSize,
                          PUCHAR secret, ULONG secretSize, ULONG flags) {
    (void)object;
    (void)objectSize;
    (void)secret;
    (void)secretSize;
    (void)flags;
    if (!hash)
        return -1;
    auto *state = new HashState;
    state->provider = static_cast<Provider *>(provider);
    *hash = state;
    return 0;
}

NTSTATUS BCryptHashData(BCRYPT_HASH_HANDLE hash, PUCHAR input, ULONG size, ULONG flags) {
    (void)flags;
    auto *state = static_cast<HashState *>(hash);
    if (!state)
        return -1;
    if (input && size)
        state->buffer.append(reinterpret_cast<const char *>(input), size);
    return 0;
}

NTSTATUS BCryptFinishHash(BCRYPT_HASH_HANDLE hash, PUCHAR output, ULONG size, ULONG flags) {
    (void)flags;
    auto *state = static_cast<HashState *>(hash);
    if (!state || !output)
        return -1;
    auto result = computeHash(state->provider ? state->provider->algorithm : "SHA256", state->buffer);
    std::memcpy(output, result.data(), std::min<std::size_t>(size, result.size()));
    return 0;
}

NTSTATUS BCryptDestroyHash(BCRYPT_HASH_HANDLE hash) {
    delete static_cast<HashState *>(hash);
    return 0;
}

NTSTATUS BCryptHash(BCRYPT_ALG_HANDLE provider, PUCHAR secret, ULONG secretSize, PUCHAR input, ULONG inputSize,
                    PUCHAR output, ULONG outputSize) {
    (void)secret;
    (void)secretSize;
    auto *state = static_cast<Provider *>(provider);
    if (!state || !output)
        return -1;
    std::string data;
    if (input && inputSize)
        data.assign(reinterpret_cast<const char *>(input), inputSize);
    auto result = computeHash(state->algorithm, data);
    std::memcpy(output, result.data(), std::min<std::size_t>(outputSize, result.size()));
    return 0;
}

NTSTATUS BCryptGenerateSymmetricKey(BCRYPT_ALG_HANDLE provider, BCRYPT_KEY_HANDLE *key, PUCHAR object,
                                    ULONG objectSize, PUCHAR secret, ULONG secretSize, ULONG flags) {
    (void)object;
    (void)objectSize;
    (void)flags;
    auto *state = static_cast<Provider *>(provider);
    if (!state || !key || !secret || secretSize < 32)
        return -1;
    auto *value = new KeyState;
    std::memcpy(value->key, secret, 32);
    value->cbc = state->cbc;
    *key = value;
    return 0;
}

NTSTATUS BCryptDestroyKey(BCRYPT_KEY_HANDLE key) {
    delete static_cast<KeyState *>(key);
    return 0;
}

namespace {
NTSTATUS crypt(bool encrypting, BCRYPT_KEY_HANDLE key, PUCHAR input, ULONG inputSize, PUCHAR iv, ULONG ivSize,
               PUCHAR output, ULONG outputSize, ULONG *written) {
    auto *state = static_cast<KeyState *>(key);
    if (!state || !input || !output)
        return -1;
    Aes aes(state->key);
    unsigned char chain[16]{};
    bool useChain = state->cbc;
    if (useChain && iv && ivSize >= 16)
        std::memcpy(chain, iv, 16);
    auto blocks = inputSize / 16;
    if (blocks * 16 > outputSize)
        return -1;
    for (ULONG block = 0; block < blocks; ++block) {
        unsigned char current[16];
        std::memcpy(current, input + block * 16, 16);
        if (useChain && encrypting)
            for (int i = 0; i < 16; ++i)
                current[i] ^= chain[i];
        if (encrypting)
            aes.encryptBlock(current);
        else
            aes.decryptBlock(current);
        if (useChain && !encrypting)
            for (int i = 0; i < 16; ++i)
                current[i] ^= chain[i];
        std::memcpy(output + block * 16, current, 16);
        if (useChain)
            std::memcpy(chain, encrypting ? current : input + block * 16, 16);
    }
    if (written)
        *written = blocks * 16;
    return 0;
}
} // namespace

NTSTATUS BCryptEncrypt(BCRYPT_KEY_HANDLE key, PUCHAR input, ULONG inputSize, void *padding, PUCHAR iv, ULONG ivSize,
                       PUCHAR output, ULONG outputSize, ULONG *written, ULONG flags) {
    (void)padding;
    (void)flags;
    return crypt(true, key, input, inputSize, iv, ivSize, output, outputSize, written);
}

NTSTATUS BCryptDecrypt(BCRYPT_KEY_HANDLE key, PUCHAR input, ULONG inputSize, void *padding, PUCHAR iv, ULONG ivSize,
                       PUCHAR output, ULONG outputSize, ULONG *written, ULONG flags) {
    (void)padding;
    (void)flags;
    return crypt(false, key, input, inputSize, iv, ivSize, output, outputSize, written);
}

} // extern "C"
