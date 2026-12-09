#pragma once

#include "Core/Project.hpp"

#include <map>

namespace cn::studio {

std::string objectEditorName(const Json& object);
void setObjectEditorName(Json& object,std::string_view name);

Json copySceneObjects(const Document& document, const std::vector<std::string>& ids);
std::vector<std::string> duplicateSceneObjects(const Project& project,Document& document,const std::vector<std::string>& ids);
std::vector<std::string> pasteSceneObjects(const Project& project, Document& document, const std::string& parent, Json objects);
std::string importSceneComponent(const Project& project,Document& document,Json object,const Json& folders);
enum class HierarchyDrop { Inside, Before, After };
const Json* editorFolder(const Json& scene,std::string_view id);
void createEditorFolder(Document& document,const std::string& id,const std::string& parent,
                        const std::string& name,const std::vector<std::string>& members={});
void moveSceneHierarchy(Document& document,const std::vector<std::string>& ids,const std::string& target,HierarchyDrop drop);
void deleteEditorFolder(Document& document,const std::string& id);

struct SceneObjectEdit {
    std::map<std::string,Json,std::less<>> scenes;
    Json references=Json::array();
    bool changesMap=false;
};

using ReadScene = std::function<const Json&(const std::string&)>;
SceneObjectEdit planSceneDeletion(const Project& project,const std::string& scene,const std::vector<std::string>& ids,
                                  const ReadScene& readScene);
SceneObjectEdit planMapFileEdit(const Project& project,const std::string& scene,const std::string& target,
                                const std::string& path,const ReadScene& readScene);

}
