#pragma once
#include <cstdint>

// One-shot observations from the translated US code. These are host data only.
// There is no SDK call inside a guest instruction or a snapshot visitor.
namespace achievements {
struct Signals {
    bool fileLoading{}, fileLoaded{};
    bool bottle{}, key{}, trade{};
    uint8_t clear{};
};
inline Signals pending;
}
