#pragma once

#include "Core/Project.hpp"

#include <map>

namespace cn::studio {

using ProjectFileContents=std::map<fs::path,std::string>;
using PublishProjectFile=std::function<void(const fs::path&,std::string_view)>;

struct ProjectFileMove {
    fs::path source,destination;
};

struct ProjectSavePlan {
    ProjectFileContents writes,revisions;
    std::vector<fs::path> drafts;
    std::vector<ProjectFileMove> moves;
    std::vector<fs::path> deletes;
};

fs::path projectSaveJournalPath(const Project& project);
void stageLegacySceneSave(const Project& project,const ProjectFileContents& files,const std::vector<fs::path>& drafts,
                    const ProjectFileContents& sceneRevisions={});
void stageProjectSave(const Project& project,const ProjectSavePlan& save);
bool replayProjectSaveJournal(const Project& project,const PublishProjectFile& publish=writeDurableText);

}
