#include "Studio/DockLayout.hpp"

#include <algorithm>
#include <stdexcept>

namespace cn {
namespace {
constexpr std::array<std::string_view, dockAreas.size()> names{"left", "center", "right", "bottom"};

std::size_t index(DockArea area) { return static_cast<std::size_t>(area); }
}

std::string_view dockAreaName(DockArea area) { return names.at(index(area)); }

std::optional<DockArea> parseDockArea(std::string_view name) {
    const auto found = std::find(names.begin(), names.end(), name);
    if (found == names.end()) return std::nullopt;
    return dockAreas.at(found - names.begin());
}

DockLayout DockLayout::defaults() {
    DockLayout layout;
    layout.open("hierarchy", DockArea::Left);
    layout.open("inspector", DockArea::Right);
    layout.open("assets", DockArea::Bottom);
    layout.open("console", DockArea::Bottom);
    layout.open("tiles", DockArea::Bottom);
    layout.select("assets");
    return layout;
}

DockLayout DockLayout::fromJson(const Json& data, const std::function<bool(std::string_view)>& isValid) {
    if (data.at("schema") != 1) throw std::runtime_error("Unsupported Studio layout");
    DockLayout layout;
    for (const auto area : dockAreas) {
        const auto& group = data.at("areas").at(dockAreaName(area));
        const auto& tabs = group.at("tabs");
        if (!tabs.is_array()) throw std::runtime_error("Studio tabs must be an array");
        for (const auto& entry : tabs) {
            const auto tab = entry.get<std::string>();
            if (isValid(tab) && !layout.areaOf(tab)) layout.open(tab, area);
        }
        const auto selected = group.value("selected", std::string{});
        if (layout.areaOf(selected) == area) layout.select(selected);
    }
    return layout;
}

Json DockLayout::toJson() const {
    auto areas = Json::object();
    for (const auto area : dockAreas) {
        const auto& entry = group(area);
        areas[dockAreaName(area)] = {{"tabs", entry.tabs}, {"selected", entry.selected}};
    }
    return {{"schema", 1}, {"areas", std::move(areas)}};
}

const DockGroup& DockLayout::group(DockArea area) const { return groups_.at(index(area)); }

std::optional<DockArea> DockLayout::areaOf(std::string_view tab) const {
    for (const auto area : dockAreas) {
        const auto& tabs = group(area).tabs;
        if (std::find(tabs.begin(), tabs.end(), tab) != tabs.end()) return area;
    }
    return std::nullopt;
}

void DockLayout::open(std::string tab, DockArea area) {
    if (tab.empty()) return;
    if (areaOf(tab)) { select(tab); return; }
    auto& target = groups_[index(area)];
    target.tabs.push_back(tab);
    target.selected = std::move(tab);
}

void DockLayout::move(std::string tab, DockArea area, std::size_t position) {
    const auto source = areaOf(tab);
    if (!source) return;
    auto& target = groups_[index(area)];
    if (*source == area) {
        const auto previous = static_cast<std::size_t>(std::find(target.tabs.begin(), target.tabs.end(), tab) - target.tabs.begin());
        if (previous < position) --position;
    }
    close(tab);
    target.tabs.insert(target.tabs.begin() + std::min(position, target.tabs.size()), tab);
    target.selected = std::move(tab);
}

void DockLayout::close(std::string_view tab) {
    const auto area = areaOf(tab);
    if (!area) return;
    auto& source = groups_[index(*area)];
    const auto found = std::find(source.tabs.begin(), source.tabs.end(), tab);
    const auto position = static_cast<std::size_t>(found - source.tabs.begin());
    const bool selected = source.selected == tab;
    source.tabs.erase(found);
    if (selected) source.selected = source.tabs.empty() ? std::string{} : source.tabs[std::min(position, source.tabs.size() - 1)];
}

void DockLayout::select(std::string_view tab) {
    if (const auto area = areaOf(tab)) groups_[index(*area)].selected = tab;
}

}
