#pragma once
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace wire_server
{

// "--name value" pairs. Null when an argument is not one of `names`, is given
// twice or has no value.
inline std::optional<std::map<std::string, std::string, std::less<>>>
ParseOptions(std::span<char *const> arguments, std::span<const std::string_view> names)
{
    std::map<std::string, std::string, std::less<>> options;
    for (std::size_t i = 0; i < arguments.size(); i += 2)
    {
        const std::string_view name = arguments[i];
        if (i + 1 == arguments.size() || std::ranges::find(names, name) == names.end() ||
            !options.try_emplace(std::string(name), arguments[i + 1]).second)
        {
            return std::nullopt;
        }
    }
    return options;
}

// A whole number no larger than `T` holds.
template <typename T> std::optional<T> ParseNumber(std::string_view text)
{
    T value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value < 0)
    {
        return std::nullopt;
    }
    return value;
}

} // namespace wire_server
