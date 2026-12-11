#include "UI/NovelTextLayout.hpp"
#include "Core/Novel.hpp"

#include <RmlUi/Core/StringUtilities.h>

#include <algorithm>
#include <cstdint>

namespace cn {
namespace {

enum class Grapheme { Other, Control, CR, Extend, L, LF, LV, LVT, T, V, SpacingMark, Prepend, Regional, ZWJ };
enum class Indic { None, Consonant, Extend, Linker };

struct Properties {
    std::uint32_t first=0, last=0;
    Grapheme grapheme=Grapheme::Other;
    Indic indic=Indic::None;
    bool pictograph=false, alphanumeric=false;
};

constexpr Properties ranges[]={
#include "NovelGraphemeProperties.inc"
};

Properties properties(std::uint32_t point) {
    if (point>=0xac00 && point<=0xd7a3)
        return {point,point,(point-0xac00)%28==0?Grapheme::LV:Grapheme::LVT,Indic::None,false,true};
    const auto range=std::ranges::lower_bound(ranges,point,{},&Properties::last);
    return range!=std::end(ranges) && range->first<=point?*range:Properties{};
}

bool control(Grapheme value) {
    return value==Grapheme::Control || value==Grapheme::CR || value==Grapheme::LF;
}

bool joinHangul(Grapheme left,Grapheme right) {
    return (left==Grapheme::L && (right==Grapheme::L || right==Grapheme::V || right==Grapheme::LV || right==Grapheme::LVT)) ||
        ((left==Grapheme::LV || left==Grapheme::V) && (right==Grapheme::V || right==Grapheme::T)) ||
        ((left==Grapheme::LVT || left==Grapheme::T) && right==Grapheme::T);
}

struct BreakContext {
    Grapheme previous=Grapheme::Other;
    bool afterPictograph=false, emojiJoiner=false;
    unsigned regional=0;
    enum class Conjunct { None, Consonant, Linked } conjunct=Conjunct::None;

    // Rules GB3–GB999 in Unicode Standard Annex #29.
    bool joins(const Properties& current) const {
        const auto next=current.grapheme;
        if (previous==Grapheme::CR && next==Grapheme::LF) return true;
        if (control(previous) || control(next)) return false;
        return joinHangul(previous,next) || next==Grapheme::Extend || next==Grapheme::ZWJ ||
            next==Grapheme::SpacingMark || previous==Grapheme::Prepend ||
            (conjunct==Conjunct::Linked && current.indic==Indic::Consonant) ||
            (emojiJoiner && current.pictograph) ||
            (next==Grapheme::Regional && regional%2==1);
    }

    void consume(const Properties& current) {
        previous=current.grapheme;
        emojiJoiner=previous==Grapheme::ZWJ && afterPictograph;
        afterPictograph=current.pictograph || (previous==Grapheme::Extend && afterPictograph);
        regional=previous==Grapheme::Regional?regional+1:0;
        switch (current.indic) {
            case Indic::Consonant: conjunct=Conjunct::Consonant; break;
            case Indic::Linker: if (conjunct!=Conjunct::None) conjunct=Conjunct::Linked; break;
            case Indic::Extend: break;
            case Indic::None: conjunct=Conjunct::None; break;
        }
    }
};

}

std::vector<std::size_t> novelGraphemeBoundaries(std::string_view text) {
    std::vector<std::size_t> boundaries{0};
    if (text.empty()) return boundaries;
    BreakContext context;
    const auto end=text.data()+text.size();
    for (auto cursor=text.data();cursor!=end;) {
        const auto current=properties(static_cast<std::uint32_t>(Rml::StringUtilities::ToCharacter(cursor,end)));
        if (cursor!=text.data() && !context.joins(current))
            boundaries.push_back(static_cast<std::size_t>(cursor-text.data()));
        context.consume(current);
        cursor=Rml::StringUtilities::SeekForwardUTF8(cursor+1,end);
    }
    boundaries.push_back(text.size());
    return boundaries;
}

std::vector<std::size_t> novelTextBoundaries(const NovelText& text,std::size_t begin,std::size_t end) {
    auto boundaries=novelGraphemeBoundaries(std::string_view(text.plain).substr(begin,end-begin));
    if (text.rubyRanges.empty()) return boundaries;
    std::erase_if(boundaries,[&](std::size_t relative) {
        const auto offset=begin+relative;
        const auto ruby=std::ranges::upper_bound(text.rubyRanges,offset,{},&std::pair<std::size_t,std::size_t>::second);
        return relative!=0 && offset!=end && ruby!=text.rubyRanges.end() && ruby->first<offset;
    });
    return boundaries;
}

bool novelUsesRightToLeftLayout(std::string_view language) {
    const auto primary=language.substr(0,language.find('-'));
    return primary=="ar" || primary=="fa" || primary=="ur" || primary=="ps" ||
           primary=="he" || primary=="yi";
}

bool novelGraphemeHasSpeechSound(std::string_view text) {
    return !text.empty() && properties(static_cast<std::uint32_t>(
        Rml::StringUtilities::ToCharacter(text.data(),text.data()+text.size()))).alphanumeric;
}

}
