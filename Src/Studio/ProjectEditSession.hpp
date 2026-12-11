#pragma once

#include "Core/Project.hpp"

#include <map>

namespace cn::studio {

class ProjectEditSession {
public:
    using StagedScenes = std::map<std::string,Document,std::less<>>;

    Document& attach(const std::string& id,Document document);
    void detach(const std::string& id) { scenes_.erase(id); }
    void clear() { scenes_.clear(); }

    static Json changeScene(const Project& project,Document& document,const Json& command);
    static void addCanvas(const Project& project,Document& document,const std::string& id,
                          const std::string& name,const std::string& asset,const std::string& source);
    Json sharedMapConflicts(const Project& project,const StagedScenes& stages) const;
    Document::HistoryGroup apply(StagedScenes& stages,const std::string& origin);

private:
    std::map<std::string,Document,std::less<>> scenes_;
};

}
