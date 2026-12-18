#pragma once
#include <stdexcept>
#include <string>

namespace Hazel::SaveNames {
inline std::string Fold(std::string name) {
    for (char& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return name;
}

struct Entries {
    bool Exact = false;
    std::string Alias;
    void Add(const std::string& actual, const std::string& requested) {
        if (actual == requested) Exact = true;
        else if (Fold(actual) == Fold(requested)) Alias = actual;
    }
    void Check(const std::string& requested, bool present, bool writing) const {
        // A folding volume may retain just the other spelling after an old overwrite.
        // A read still needs a matching envelope. This never permits replacement.
        if (present && !writing && !Alias.empty()) return;
        if ((!Alias.empty() && (writing || !Exact)) || Exact != present)
            throw std::runtime_error("Ambiguous save spelling " + requested + " / " + Alias +
                                     ". Preserve both histories and use the original spelling.");
    }
};
}
