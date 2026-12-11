#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

namespace cn {

struct NovelText;

// UTF-8 byte offsets, including the beginning and end of the string.
std::vector<std::size_t> novelGraphemeBoundaries(std::string_view text);
// Byte offsets relative to the slice. Keep each ruby base and annotation together.
std::vector<std::size_t> novelTextBoundaries(const NovelText& text,std::size_t begin,std::size_t end);
bool novelGraphemeHasSpeechSound(std::string_view text);
bool novelUsesRightToLeftLayout(std::string_view language);

}
