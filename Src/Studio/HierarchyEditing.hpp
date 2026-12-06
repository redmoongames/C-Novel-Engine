#pragma once

#include "Core/Project.hpp"

namespace cn::studio {

Json copySceneObjects(const Document& document, const std::vector<std::string>& ids);
std::vector<std::string> duplicateSceneObjects(Document& document, const std::vector<std::string>& ids);
std::vector<std::string> pasteSceneObjects(const Project& project, Document& document, const std::string& parent, Json objects);
void deleteSceneObjects(Document& document, const std::vector<std::string>& ids);

}
