#include "Studio/DockLayout.hpp"

#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main() {
    using cn::DockArea;
    try {
        auto layout=cn::DockLayout::defaults();
        require(layout.group(DockArea::Center).tabs.empty(),"The center must be available before opening scenes");
        require(layout.group(DockArea::Bottom).selected=="assets","Assets should be shown first");
        layout.open("scene:mansion",DockArea::Center);
        layout.open("scene:prologue",DockArea::Center);
        layout.move("scene:mansion",DockArea::Center,2);
        require(layout.group(DockArea::Center).tabs==std::vector<std::string>{"scene:prologue","scene:mansion"},
                "Moving within a region must reorder tabs");
        layout.move("hierarchy",DockArea::Right,0);
        require(layout.group(DockArea::Left).tabs.empty() && layout.group(DockArea::Left).selected.empty(),
                "A region can remain empty after its final tab moves");
        require(layout.group(DockArea::Right).selected=="hierarchy","The moved tab must be selected at its destination");
        layout.move("scene:prologue",DockArea::Left,0);
        layout.close("hierarchy");
        require(layout.group(DockArea::Right).selected=="inspector","Closing a tab should choose its neighbor");
        require(layout.group(DockArea::Left).selected=="scene:prologue","Scenes must be movable into an empty side area");
        layout.open("scene:prologue",DockArea::Bottom);
        require(layout.areaOf("scene:prologue")==DockArea::Left,"Opening an existing scene must preserve its placement");
        const auto disk=layout.toJson();
        require(cn::DockLayout::fromJson(disk,[](std::string_view){return true;}).toJson()==disk,
                "Order, selection and closed panels must round trip");
        auto edited=disk;
        edited["areas"]["center"]["tabs"].push_back("scene:prologue");
        edited["areas"]["center"]["tabs"].push_back("scene:missing");
        const auto recovered=cn::DockLayout::fromJson(edited,[](std::string_view key){return key!="scene:missing";});
        require(recovered.toJson()==disk,"Restoring should remove duplicate tabs and unavailable scenes");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
