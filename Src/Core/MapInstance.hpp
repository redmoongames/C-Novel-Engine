#pragma once

#include "Core/Project.hpp"

namespace cn {

void instantiateMapObjects(Json& resource,const Json& instance,std::string_view sceneId,bool scoped);
Json storeMapObjects(Json& resource,const std::string& resourceId,std::string_view sceneId,bool scoped);
void validateMapSpawnPoints(const Json& points);

}
