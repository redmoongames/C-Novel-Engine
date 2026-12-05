#pragma once

#include "Core/Project.hpp"

#include <array>
#include <optional>

namespace cn {

enum class DockArea { Left, Center, Right, Bottom };

inline constexpr std::array dockAreas{DockArea::Left, DockArea::Center, DockArea::Right, DockArea::Bottom};

std::string_view dockAreaName(DockArea area);
std::optional<DockArea> parseDockArea(std::string_view name);

struct DockGroup {
    std::vector<std::string> tabs;
    std::string selected;
};

class DockLayout {
public:
    static DockLayout defaults();
    static DockLayout fromJson(const Json& data, const std::function<bool(std::string_view)>& isValid);
    Json toJson() const;

    const DockGroup& group(DockArea area) const;
    std::optional<DockArea> areaOf(std::string_view tab) const;
    void open(std::string tab, DockArea area);
    void move(std::string tab, DockArea area, std::size_t position);
    void close(std::string_view tab);
    void select(std::string_view tab);

private:
    std::array<DockGroup, dockAreas.size()> groups_;
};

}
