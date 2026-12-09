#pragma once

#include "Core/Project.hpp"

#include <array>
#include <map>

namespace cn::studio {

enum class DropZone { Tabs, Center, Left, Right, Top, Bottom };

struct WorkspacePane {
    int group = 0;
    std::vector<std::string> tabs;
    std::string selected;
    std::vector<WorkspacePane> children;
    bool sideBySide = true;
    double ratio = .5;
};

struct WorkspaceWindow {
    WorkspacePane root;
    std::array<int,4> bounds;
};

class WorkspaceLayout {
public:
    static WorkspaceLayout defaults();
    static WorkspaceLayout restore(const Json& state, const std::function<bool(std::string_view)>& available);
    Json save() const;

    WorkspacePane root{1};
    std::map<int,WorkspaceWindow> floating;
    const WorkspacePane* group(int id) const;
    int groupWith(std::string_view tab) const;
    int windowWith(int group) const;
    int editorGroup() const;
    void open(std::string tab, int group);
    void activate(std::string_view tab);
    void move(std::string_view tab, int target, DropZone zone, std::size_t index);
    int detach(std::string_view tab,std::array<int,4> bounds);
    void close(const std::vector<std::string>& tabs);

private:
    WorkspacePane* mutableGroup(int id);
    void prune();
    int nextGroup_ = 2;
};

}
