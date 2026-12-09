#pragma once

#include "Core/Project.hpp"

namespace cn {

Json instantiateMapObjects(Json& resource,const Json& instance,std::string_view sceneId,bool scoped);
Json storeMapObjects(Json& resource,const std::string& resourceId,std::string_view sceneId,bool scoped,const Json& instanceAliases);
void rewriteMapSceneLinks(Json& node,std::string_view sourceScene,std::string_view destinationScene,
                          const std::function<const std::string*(const std::string&)>& replacement);
void validateMapSpawnPoints(const Json& points);

}
