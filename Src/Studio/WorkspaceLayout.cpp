#include "Studio/WorkspaceLayout.hpp"

#include <algorithm>
#include <cmath>

namespace cn::studio {
namespace {

template<class Pane, class Match>
Pane* findPane(Pane& pane, const Match& matches) {
    if (pane.children.empty()) return matches(pane) ? &pane : nullptr;
    for (auto& child : pane.children)
        if (auto* found=findPane(child,matches)) return found;
    return nullptr;
}

void erase(WorkspacePane& pane, std::string_view tab) {
    const auto item=std::ranges::find(pane.tabs,tab);
    if (item==pane.tabs.end()) return;
    const auto position=static_cast<std::size_t>(item-pane.tabs.begin());
    pane.tabs.erase(item);
    if (pane.selected==tab)
        pane.selected=pane.tabs.empty()?std::string{}:pane.tabs[std::min(position,pane.tabs.size()-1)];
}

bool collapse(WorkspacePane& pane) {
    if (pane.children.empty()) return pane.tabs.empty();
    const bool firstEmpty=collapse(pane.children.front());
    const bool secondEmpty=collapse(pane.children.back());
    if (firstEmpty && secondEmpty) {
        auto remaining=std::move(pane.children.front());
        pane=std::move(remaining);
        return true;
    }
    if (firstEmpty || secondEmpty) {
        auto remaining=std::move(pane.children[firstEmpty?1:0]);
        pane=std::move(remaining);
    }
    return false;
}

WorkspacePane split(WorkspacePane first, WorkspacePane second, bool sideBySide, double ratio=.5) {
    WorkspacePane pane;
    pane.children.push_back(std::move(first));
    pane.children.push_back(std::move(second));
    pane.sideBySide=sideBySide;
    pane.ratio=ratio;
    return pane;
}

Json writePane(const WorkspacePane& pane) {
    if (pane.children.empty()) return {{"tabs",pane.tabs},{"selected",pane.selected}};
    return {{"axis",pane.sideBySide?"horizontal":"vertical"},{"ratio",pane.ratio},
            {"first",writePane(pane.children.front())},{"second",writePane(pane.children.back())}};
}

struct LayoutReader {
    const std::function<bool(std::string_view)>& available;
    std::set<std::string> used;
    int nextGroup=1;

    WorkspacePane readGroup(const Json& data) {
        WorkspacePane pane{nextGroup++};
        for (const auto& tab : data.at("tabs").get<std::vector<std::string>>())
            if (available(tab) && used.insert(tab).second) pane.tabs.push_back(tab);
        pane.selected=data.value("selected",std::string{});
        if (std::ranges::find(pane.tabs,pane.selected)==pane.tabs.end())
            pane.selected=pane.tabs.empty()?std::string{}:pane.tabs.front();
        return pane;
    }

    WorkspacePane read(const Json& data, int depth=0) {
        if (depth>32 || nextGroup>256) throw std::runtime_error("Studio workspace is too large");
        if (data.contains("tabs")) return readGroup(data);
        const auto axis=data.at("axis").get<std::string>();
        const auto ratio=data.at("ratio").get<double>();
        if ((axis!="horizontal" && axis!="vertical") || !std::isfinite(ratio))
            throw std::runtime_error("Invalid Studio workspace split");
        auto first=read(data.at("first"),depth+1);
        auto second=read(data.at("second"),depth+1);
        return split(std::move(first),std::move(second),axis=="horizontal",std::clamp(ratio,.05,.95));
    }
};

}

WorkspaceLayout WorkspaceLayout::defaults() {
    WorkspaceLayout result;
    auto left=split(WorkspacePane{1,{"hierarchy"},"hierarchy"},
                    WorkspacePane{4,{"assets"},"assets"},false,.55);
    auto center=split(WorkspacePane{2,{"game"},"game"},WorkspacePane{5,{"console"},"console"},false,.76);
    auto right=WorkspacePane{3,{"inspector"},"inspector"};
    result.root=split(std::move(left),split(std::move(center),std::move(right),true,2./3.),true,.25);
    result.nextGroup_=6;
    return result;
}

WorkspaceLayout WorkspaceLayout::restore(const Json& state, const std::function<bool(std::string_view)>& available) {
    WorkspaceLayout result;
    LayoutReader reader{available};
    const auto version=state.at("schema").get<int>();
    if (version==2) {
        result.root=reader.read(state.at("root"));
        for (const auto& data:state.value("windows",Json::array())) {
            const auto id=reader.nextGroup++;
            auto window=reader.read(data.at("root"));
            const auto bounds=data.at("bounds").get<std::array<int,4>>();
            if (!collapse(window)) result.floating.emplace(id,WorkspaceWindow{std::move(window),bounds});
        }
    }
    else if (version==1) {
        const auto& areas=state.at("areas");
        auto left=reader.readGroup(areas.at("left"));
        auto center=reader.readGroup(areas.at("center"));
        auto right=reader.readGroup(areas.at("right"));
        auto bottom=reader.readGroup(areas.at("bottom"));
        result.root=split(split(std::move(left),split(std::move(center),std::move(right),true,.74),true,.20),
                          std::move(bottom),false,.75);
    } else throw std::runtime_error("Unsupported Studio workspace version");
    if (version==2) collapse(result.root);
    result.nextGroup_=reader.nextGroup;
    return result;
}

Json WorkspaceLayout::save() const {
    Json state={{"schema",2},{"root",writePane(root)}};
    for (const auto& [id,window]:floating)
        state["windows"].push_back({{"root",writePane(window.root)},{"bounds",window.bounds}});
    return state;
}

const WorkspacePane* WorkspaceLayout::group(int id) const {
    const auto match=[id](const auto& pane){ return pane.group==id; };
    if (const auto* result=findPane(root,match)) return result;
    for (const auto& [key,window]:floating)
        if (const auto* result=findPane(window.root,match)) return result;
    return nullptr;
}

WorkspacePane* WorkspaceLayout::mutableGroup(int id) {
    return const_cast<WorkspacePane*>(std::as_const(*this).group(id));
}

int WorkspaceLayout::groupWith(std::string_view tab) const {
    const auto match=[tab](const auto& group){ return std::ranges::find(group.tabs,tab)!=group.tabs.end(); };
    if (const auto* pane=findPane(root,match)) return pane->group;
    for (const auto& [id,window]:floating)
        if (const auto* pane=findPane(window.root,match)) return pane->group;
    return 0;
}

int WorkspaceLayout::windowWith(int group) const {
    for (const auto& [id,window]:floating)
        if (findPane(window.root,[group](const auto& pane){ return pane.group==group; })) return id;
    return 0;
}

int WorkspaceLayout::editorGroup() const {
    if (const auto* empty=findPane(root,[](const auto& group){ return group.tabs.empty(); })) return empty->group;
    if (const auto* docs=findPane(root,[](const auto& group){
        return std::ranges::any_of(group.tabs,[](const auto& tab){ return tab.starts_with("scene:") || tab.starts_with("asset:"); });
    })) return docs->group;
    if (const auto* game=findPane(root,[](const auto& pane){ return std::ranges::find(pane.tabs,"game")!=pane.tabs.end(); }))
        return game->group;
    return findPane(root,[](const auto&){ return true; })->group;
}

void WorkspaceLayout::open(std::string tab, int id) {
    if (groupWith(tab)) { activate(tab); return; }
    if (auto* pane=mutableGroup(id)) {
        pane->tabs.push_back(tab);
        pane->selected=std::move(tab);
    }
}

void WorkspaceLayout::activate(std::string_view tab) {
    if (auto* pane=mutableGroup(groupWith(tab))) pane->selected=tab;
}

void WorkspaceLayout::move(std::string_view tab, int targetId, DropZone zone, std::size_t index) {
    const std::string key(tab);
    const auto sourceId=groupWith(key);
    auto* source=mutableGroup(sourceId);
    auto* target=mutableGroup(targetId);
    if (!source || !target) return;
    const bool edge=zone!=DropZone::Tabs && zone!=DropZone::Center;
    if (source==target && edge && source->tabs.size()==1) return;
    if (zone==DropZone::Tabs && source==target) {
        const auto old=std::ranges::find(source->tabs,key)-source->tabs.begin();
        if (static_cast<std::size_t>(old)<index) --index;
    }
    erase(*source,key);
    if (edge && !target->tabs.empty()) {
        auto splitOff=WorkspacePane{nextGroup_++,{key},key};
        auto existing=std::move(*target);
        const bool horizontal=zone==DropZone::Left || zone==DropZone::Right;
        if (zone==DropZone::Left || zone==DropZone::Top)
            *target=split(std::move(splitOff),std::move(existing),horizontal);
        else *target=split(std::move(existing),std::move(splitOff),horizontal);
    } else {
        const auto position=zone==DropZone::Tabs?std::min(index,target->tabs.size()):target->tabs.size();
        target->tabs.insert(target->tabs.begin()+position,key);
        target->selected=key;
    }
    prune();
}

int WorkspaceLayout::detach(std::string_view tab,std::array<int,4> bounds) {
    const auto groupId=groupWith(tab);
    auto* source=mutableGroup(groupId);
    if (!source) return 0;
    const auto key=std::string(tab);
    const auto existing=windowWith(groupId);
    if (existing && &floating.at(existing).root==source && source->tabs.size()==1) {
        floating.at(existing).bounds=bounds;
        return existing;
    }
    erase(*source,key);
    const auto windowId=nextGroup_++;
    floating.emplace(windowId,WorkspaceWindow{WorkspacePane{nextGroup_++,{key},key},bounds});
    prune();
    return windowId;
}

void WorkspaceLayout::close(const std::vector<std::string>& tabs) {
    for (const auto& tab : tabs)
        if (auto* pane=mutableGroup(groupWith(tab))) erase(*pane,tab);
    prune();
}

void WorkspaceLayout::prune() {
    collapse(root);
    for (auto it=floating.begin();it!=floating.end();) {
        if (collapse(it->second.root)) it=floating.erase(it);
        else ++it;
    }
}

}
