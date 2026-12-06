#pragma once

#include "World/Map2D.hpp"

namespace cn::studio {

struct InspectorEdit {
    std::string section, field;
    Json value;
};

void editInspector(const Project& project, Document& document, const Map2D* map,
                   const std::vector<std::string>& ids, const InspectorEdit& edit);

}
