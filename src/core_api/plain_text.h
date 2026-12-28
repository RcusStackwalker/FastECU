#pragma once
#include <algorithm>
#include <string>
#include <string_view>

namespace fastecu::core_api
{

// `text` with everything but printable ASCII, tabs and line feeds replaced by
// '?'. Some of it comes from the adapter, and a stray byte that is not valid
// UTF-8 can end an Android app.
inline std::string PlainText(std::string_view text)
{
    std::string plain(text);
    std::ranges::replace_if(plain, [](char c) { return (c < ' ' || c > '~') && c != '\n' && c != '\t'; }, '?');
    return plain;
}

} // namespace fastecu::core_api
