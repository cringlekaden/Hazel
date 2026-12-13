#include "hzpch.h"
#include "ManagedString.h"
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <new>
#include <stdexcept>

namespace Hazel::ManagedStrings {
    Output AllocateOutput(size_t bytes)
    {
        // An empty allocated string is distinct from a null output.
        auto* data = std::malloc(bytes ? bytes : 1);
        if (!data)
            throw std::bad_alloc();
        return {data, bytes};
    }

    Output CopyOutput(std::string_view value)
    {
        auto output = AllocateOutput(value.size());
        if (!value.empty())
            std::memcpy(output.Data, value.data(), value.size());
        return output;
    }

    void ReleaseBuffer(void* data)
    {
        std::free(data);
    }

    std::string Read(Input value, size_t maxUnits, size_t maxBytes,
                     const char* subject, NulPolicy nul) {
        if (!value.Data)
            return {};
        const auto length = value.Length;
        auto reject = [subject](const char* reason) {
            throw std::invalid_argument(std::string(subject) + reason);
        };
        if (length > maxUnits)
            reject(" exceeds its UTF-16 input limit");
        const auto* chars = value.Data;
        auto scalar = [&](size_t& index) -> uint32_t {
            uint32_t c = chars[index++];
            if (!c && nul == NulPolicy::Reject)
                reject(" cannot contain embedded NUL");
            if (c >= 0xd800 && c <= 0xdbff) {
                if (index == length || chars[index] < 0xdc00 || chars[index] > 0xdfff)
                    reject(" contains an unpaired UTF-16 surrogate");
                return 0x10000 + ((c - 0xd800) << 10) + (chars[index++] - 0xdc00);
            }
            if (c >= 0xdc00 && c <= 0xdfff)
                reject(" contains an unpaired UTF-16 surrogate");
            return c;
        };
        size_t bytes = 0;
        for (size_t i = 0; i < length;) {
            const auto c = scalar(i);
            const size_t count = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
            if (count > maxBytes - bytes)
                reject(" exceeds its UTF-8 byte limit");
            bytes += count;
        }
        std::string result;
        result.reserve(bytes);
        for (size_t i = 0; i < length;) {
            const auto c = scalar(i);
            if (c < 0x80)
                result.push_back(char(c));
            else if (c < 0x800) {
                result.push_back(char(0xc0 | (c >> 6)));
                result.push_back(char(0x80 | (c & 0x3f)));
            } else if (c < 0x10000) {
                result.push_back(char(0xe0 | (c >> 12)));
                result.push_back(char(0x80 | ((c >> 6) & 0x3f)));
                result.push_back(char(0x80 | (c & 0x3f)));
            } else {
                result.push_back(char(0xf0 | (c >> 18)));
                result.push_back(char(0x80 | ((c >> 12) & 0x3f)));
                result.push_back(char(0x80 | ((c >> 6) & 0x3f)));
                result.push_back(char(0x80 | (c & 0x3f)));
            }
        }
        return result;
    }
}
