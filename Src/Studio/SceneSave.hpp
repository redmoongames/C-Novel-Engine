#pragma once

#include "Core/Project.hpp"

#include <map>

namespace cn::studio {

using SceneSaveFiles=std::map<fs::path,std::string>;
using PublishSceneFile=std::function<void(const fs::path&,std::string_view)>;

fs::path sceneSaveJournal(const Project& project);
void stageSceneSave(const Project& project,const SceneSaveFiles& files,const std::vector<fs::path>& drafts,
                    const SceneSaveFiles& sceneRevisions={});
bool finishSceneSave(const Project& project,const PublishSceneFile& publish=writeDurableText);

}
