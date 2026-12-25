// System V argument classification for the call bridge in src/ffi_sysv.S.
// library.call() hands over every argument already converted to its native bit
// pattern plus a bitmask saying which of them are floating point, because the
// same 64-bit slot is an integer register on Windows and an SSE register here.
#include <cstdint>
#include <cstring>

namespace {
struct CallFrame {
    void *function;
    std::uint64_t integerRegisters[6];
    std::uint64_t vectorRegisters[8];
    std::uint64_t stackArguments[64];
    std::uint64_t stackCount;
    std::uint64_t *integerResult;
    std::uint64_t *vectorResult;
};
} // namespace

extern "C" void bgt_call_stub(CallFrame *frame);

extern "C" std::uint64_t bgt_invoke_native(void *function, const std::uint64_t *arguments, std::uint32_t count,
                                           std::uint64_t *floatingResult, std::uint32_t floatingMask) {
    CallFrame frame{};
    frame.function = function;
    std::uint32_t integers = 0, vectors = 0, stack = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        auto value = arguments ? arguments[i] : 0;
        bool floating = (floatingMask & (1u << i)) != 0;
        if (floating) {
            if (vectors < 8)
                frame.vectorRegisters[vectors++] = value;
            else if (stack < 64)
                frame.stackArguments[stack++] = value;
        } else {
            if (integers < 6)
                frame.integerRegisters[integers++] = value;
            else if (stack < 64)
                frame.stackArguments[stack++] = value;
        }
    }
    frame.stackCount = stack;
    std::uint64_t integerResult = 0, vectorResult = 0;
    frame.integerResult = &integerResult;
    frame.vectorResult = &vectorResult;
    bgt_call_stub(&frame);
    if (floatingResult)
        *floatingResult = vectorResult;
    return integerResult;
}
