#pragma once

#include "Core/Project.hpp"

namespace cn {

Json prefabFromObject(const Json& object);
Json objectPrefab(const Project& project,const std::string& asset);

}
