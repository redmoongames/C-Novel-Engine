#include "Core/ProjectPreparation.hpp"
#include "Core/AssetPackage.hpp"
#include "Core/NovelView.hpp"

#include "AI/LuaBehavior.hpp"
#include "AI/LuaGameplayModule.hpp"
#include "AI/LuaVm.hpp"
#include "Core/Construction.hpp"
#include "Core/GameScreen.hpp"
#include "Core/Gameplay.hpp"
#include "Core/GameplayModules.hpp"
#include "Core/ItemContainers.hpp"
#include "Core/Novel.hpp"

#include <libxml/parser.h>
#include <libxml/tree.h>

#include <algorithm>
#include <limits>
#include <regex>
#include <utility>

namespace cn {
namespace {

const Json& member(const Json& object,const char* key) {
    static const Json missing;
    if (const auto found=object.find(key);found!=object.end()) return *found;
    return missing;
}

std::string string(const Json& object,const char* key) {
    const auto& value=member(object,key);
    return value.is_string()?value.get<std::string>():std::string{};
}

std::string pathString(const fs::path& path) {
    const auto utf8=path.generic_u8string();
    return {utf8.begin(),utf8.end()};
}

template <typename Visitor>
void visitObjects(const Json& value,const Visitor& visit) {
    if (value.is_object()) visit(value);
    if (value.is_structured())
        for (const auto& child:value) visitObjects(child,visit);
}

class Preparation {
public:
    explicit Preparation(const Project& project,const ProjectReferenceSources* drafts=nullptr,bool strictDependencies=false)
        : project_(project),root_(project.root()),drafts_(drafts),strictDependencies_(strictDependencies) {}

    Json run() {
        try {
            issues_=project_.validate();
            for (auto& issue:issues_) {
                if (!issue.contains("code")) issue["code"]="project.invalid";
                if (!issue.contains("severity")) issue["severity"]="error";
            }
            collect();
        } catch (const std::exception& error) {
            issue("project.invalid",pathString(project_.manifest.filename()),error.what());
        }
        return {{"ok",issues_.empty()},{"issues",std::move(issues_)},{"files",files_},
                {"incoming",std::move(incoming_)}};
    }

    Json referenceIndex() {
        collect();
        return std::move(incoming_);
    }

private:
    const Project& project_;
    fs::path root_;
    const ProjectReferenceSources* drafts_;
    bool strictDependencies_;
    Json issues_=Json::array();
    std::set<std::string> files_;
    std::set<std::string> scanned_;
    std::set<std::pair<std::string,ScriptMode>> scripts_;
    struct CanvasAction { std::string target,field; long line; };
    std::map<std::string,std::vector<CanvasAction>,std::less<>> markupCanvasActions_;
    std::string source_;
    Json incoming_={{"assets",Json::object()},{"scenes",Json::object()}};

    std::string assetText(const fs::path& path) const {
        if (drafts_ && drafts_->asset)
            if (auto text=drafts_->asset(path)) return std::move(*text);
        return readText(path);
    }

    void recordReference(const char* type,std::string_view target,Json context=Json::object()) {
        if (source_.empty() || target.empty()) return;
        context["file"]=source_;
        auto& edges=incoming_[type][std::string(target)];
        if (std::ranges::find(edges,context)==edges.end()) edges.push_back(std::move(context));
    }

    void sceneReference(std::string_view target,std::string_view map,std::string_view spawn,Json context) {
        if (!map.empty()) context["map"]=map;
        if (!spawn.empty()) context["spawn"]=spawn;
        recordReference("scenes",target,std::move(context));
    }

    void issue(std::string_view code,std::string path,std::string message) {
        issues_.push_back({{"code",code},{"severity","error"},{"path",std::move(path)},
                           {"message",std::move(message)}});
    }

    fs::path resolve(const fs::path& base,std::string_view reference) const {
        const auto path=fs::path(std::u8string(reference.begin(),reference.end()));
        if (path.empty() || path.has_root_path()) return {};
        const auto candidate=(base/path).lexically_normal();
        if (!containsPath(root_,candidate) || !fs::is_regular_file(candidate)) return {};
        return candidate;
    }

    void remember(const fs::path& path) {
        if (!path.empty() && path!=project_.manifest)
            files_.insert(pathString(path.lexically_relative(root_)));
    }

    void file(const fs::path& base,std::string_view reference) {
        if (reference.empty()) return;
        const auto path=resolve(base,reference);
        if (path.empty()) {
            if (strictDependencies_)
                issue("dependency.missing",source_,"Cannot find required project file: "+std::string(reference));
            return;
        }
        remember(path);
        const auto relative=pathString(path.lexically_relative(root_));
        recordReference("assets",relative);
        if (!scanned_.insert(relative).second) return;
        auto owner=std::exchange(source_,relative);
        try {
            scanFile(path);
        } catch (const std::exception& error) {
            issue("dependency.invalid",relative,error.what());
        }
        source_=std::move(owner);
    }

    void uiReference(const fs::path& parent,std::string ref) {
        if (ref.empty() || ref.starts_with('#') || ref.starts_with("//") || ref.find(':')!=ref.npos) return;
        std::replace(ref.begin(),ref.end(),'\\','/');
        if (ref.starts_with('/')) file(root_,std::string_view(ref).substr(1));
        else file(parent,ref);
    }

    void styleReferences(const fs::path& parent,const std::string& source) {
        static const std::regex refs(R"css(/\*[\s\S]*?\*/|\b(?:url|(?:cn-)?image)\(\s*(?:"([^"]*)"|'([^']*)'|([^\s),]+))|@import\s+["']([^"']+)["'])css",
                                     std::regex::icase);
        for (auto it=std::sregex_iterator(source.begin(),source.end(),refs);it!=std::sregex_iterator();++it) {
            for (std::size_t part=1;part<it->size();++part) {
                if (!(*it)[part].matched) continue;
                uiReference(parent,it->str(part));
                break;
            }
        }
    }

    void readMarkupReferences(const fs::path& parent,const std::string& text) {
        if (text.size()>std::numeric_limits<int>::max()) return;
        const std::unique_ptr<xmlDoc,decltype(&xmlFreeDoc)> document(
            xmlReadMemory(text.data(),static_cast<int>(text.size()),nullptr,nullptr,
                          XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING),xmlFreeDoc);
        if (!document) return;
        const auto* root=xmlDocGetRootElement(document.get());
        const bool legacy=root && !xmlHasProp(root,BAD_CAST "version");
        const auto scan=[&](const auto& self,xmlNode* nodes)->void {
            for (auto* node=nodes;node;node=node->next) {
                if (node->type!=XML_ELEMENT_NODE) continue;
                for (const auto* key:{"href","src","style","data-cn-image","data-action","onclick"}) {
                    auto* value=xmlGetProp(node,BAD_CAST key);
                    if (!value) continue;
                    const std::string text(reinterpret_cast<const char*>(value));
                    xmlFree(value);
                    const std::string_view field(key);
                    if (field=="data-action" || field=="onclick") {
                        const auto space=text.find(' ');
                        const auto action=std::string_view(text).substr(0,space);
                        const auto target=space==text.npos?std::string_view{}:std::string_view(text).substr(space+1);
                        const auto line=xmlGetLineNo(node);
                        if (action=="load_scene" || action=="new_game") {
                            sceneReference(target,{},{},{{"field",field},{"line",line}});
                        } else {
                            const auto canvas=canvasAction(action);
                            if (canvas && !target.empty() && target.find("{{")==target.npos &&
                                !(action=="close_ui" && target=="self"))
                                markupCanvasActions_[source_].push_back({std::string(target),std::string(field),line});
                            try { (void)resolveModuleAction(project_.data,action,target); }
                            catch (const std::exception& error) {
                                issue("module.action_invalid",source_,error.what());
                                issues_.back()["line"]=line;
                                issues_.back()["field"]=field;
                            }
                        }
                    } else if (field=="style") styleReferences(parent,text);
                    else if (field=="data-cn-image" && text.starts_with("Assets/")) file(root_,text);
                    else uiReference(parent,text);
                    if (legacy && field=="src" && xmlStrEqual(node->name,BAD_CAST "img")) file(root_,text);
                }
                if (xmlStrEqual(node->name,BAD_CAST "style")) {
                    if (auto* value=xmlNodeGetContent(node)) {
                        const std::string text(reinterpret_cast<const char*>(value));
                        xmlFree(value);
                        styleReferences(parent,text);
                    }
                }
                self(self,node->children);
            }
        };
        scan(scan,xmlDocGetRootElement(document.get()));
    }

    void tilesets(const Json& map,const fs::path& base,const char* field) {
        const auto& references=member(map,field);
        for (const auto& reference:references) {
            file(base,string(reference,"source"));
            file(base,string(reference,"image"));
        }
    }

    void scanTiled(const Json& map,const fs::path& path,const fs::path& objectRoot) {
        tilesets(map,path.parent_path(),"tilesets");
        tilesets(member(map,"tileContent"),root_,"extraTilesets");
        for (const auto& layer:member(map,"layers")) {
            for (const auto& object:member(layer,"objects")) {
                for (const auto& property:member(object,"properties")) {
                    const auto name=string(property,"name");
                    if (name=="sprite" || name=="sprite_unlit" || name=="overlay_sprite" ||
                        name=="sprite_closed" || name=="sprite_open") file(objectRoot,string(property,"value"));
                }
            }
        }
    }

    void novelFiles(const fs::path& path) {
        const auto text=assetText(path);
        if (!isTextNovel(text)) {
            visitObjects(readLegacyNovel(text),[&](const Json& object) {
                for (const auto* field:{"artwork","pose","portrait","sound"}) file(root_,string(object,field));
            });
            return;
        }
        try {
            const auto program=compileProjectNovel(text,path,project_.data);
            using Kind=NovelInstruction::Kind;
            for (const auto& instruction:program.instructions) {
                if (instruction.kind==Kind::Scene || instruction.kind==Kind::Background ||
                    instruction.kind==Kind::Show || instruction.kind==Kind::Pose ||
                    instruction.kind==Kind::Portrait || instruction.kind==Kind::Voice ||
                    instruction.kind==Kind::Music || instruction.kind==Kind::Sound) file(root_,instruction.text);
                else if (instruction.kind==Kind::LoadScene)
                    sceneReference(instruction.text,{},{},{{"field","load_scene"},{"line",instruction.line}});
                else if (instruction.kind==Kind::Menu)
                    for (const auto& option:instruction.options) file(root_,option.image);
            }
        } catch (const NovelSourceError&) {
            // Project::validate reports the source error with its scene and component.
        }
    }

    void scanFile(const fs::path& path) {
        const auto extension=path.extension();
        if (extension==".ui" || extension==".rml") readMarkupReferences(path.parent_path(),assetText(path));
        else if (extension==".rcss") styleReferences(path.parent_path(),assetText(path));
        else if (extension==".novel") novelFiles(path);
        else if (strictDependencies_ && extension==".prefab") {
            const auto prefab=Json::parse(assetText(path));
            const auto& object=member(prefab,"object");
            if (object.is_object())
                sceneNodes(Json::array({object}),{},true);
        }
        else if (path.filename().string().ends_with(novelCastSuffix)) {
            const auto cast=readNovelCast(root_,Json::parse(assetText(path)));
            for (const auto& [id,character]:cast.characters) {
                file(root_,character.avatar);
                file(root_,character.portrait);
                for (const auto& [pose,portrait]:character.poses) {
                    file(root_,pose);
                    file(root_,portrait);
                }
            }
        }
        else if (extension==".tsj") file(path.parent_path(),string(readJson(path),"image"));
        else if (extension==".item") {
            const auto [id,item]=readItemAsset(project_,pathString(path.lexically_relative(root_)));
            file(root_,item.icon);
            file(root_,item.worldSprite);
        }
        else if (extension==".blueprint") {
            const auto blueprint=readJson(path);
            file(root_,string(blueprint,"prefab"));
            file(root_,string(blueprint,"scaffoldSprite"));
        } else if (extension==".prefab") {
            const auto prefab=readJson(path);
            const auto& object=member(prefab,"object");
            for (const auto* key:{"asset","overlayAsset","openAsset"}) {
                file(root_,string(object,key));
                file(root_,string(member(object,"sprite"),key));
            }
        }
        else if (extension==".furniture") {
            const auto furniture=readJson(path);
            for (const auto& view:member(furniture,"views")) file(root_,string(view,"image"));
        } else if (pathString(path.filename()).ends_with(".room-kit.json")) {
            const auto kit=readJson(path);
            visitObjects(kit,[&](const Json& part) {
                for (const auto* field:{"image","tileset","index16","definition","north","east","south","west","16","32"})
                    file(path.parent_path(),string(part,field));
            });
        }
    }

    void script(const Json& node,std::string_view scene) {
        const auto& definition=member(node,"script");
        const auto source=string(definition,"asset");
        if (source.empty() || !definition.value("enabled",true)) return;
        const auto path=resolve(root_,source);
        if (path.empty() || path.extension()!=".lua") return;
        const auto mode=scriptMode(definition);
        if (!scripts_.emplace(source,mode).second) return;
        try {
            if (mode==ScriptMode::Behavior) LuaBehavior behavior(path);
            else {
                LuaVm vm;
                loadLuaGameplayModule(vm,path);
            }
        } catch (const std::exception& error) {
            issue("script.invalid",source,error.what());
            auto& diagnostic=issues_.back();
            diagnostic["scene"]=scene;
            if (node.contains("id")) diagnostic["object"]=node.at("id");
            if (const auto line=LuaVm::sourceLine(error.what());line>0) diagnostic["line"]=line;
        }
    }

    void sceneNodes(const Json& nodes,std::string_view scene,bool enabled) {
        const auto animationAssets=[&](const Json& definition) {
            for (const auto& clip:member(member(definition,"animation"),"clips"))
                for (const auto& frame:member(clip,"frames"))
                    for (const auto& layer:member(frame,"layers"))
                        file(root_,string(layer,"asset"));
        };
        for (const auto& node:nodes) {
            if (!node.is_object()) continue;
            const bool active=enabled && node.value("enabled",true);
            if (sceneObjectType(node)=="VisualNovel" && node.value("packageComponent",std::string{})==visualNovelPackage.component)
                file(root_,visualNovelPackage.manifest());
            file(root_,string(member(node,"novelView"),"cast"));
            if (node.contains("container") || node.contains("containerWorld")) {
                file(root_,containerWorldPackage.manifest());
                file(root_,containerWorldCanvas);
            }
            if (node.contains("buildZone") || node.contains("buildDesk")) file(root_,constructionPackage.manifest());
            for (const auto& blueprint:member(member(node,"buildZone"),"blueprints"))
                if (blueprint.is_string()) file(root_,blueprint.get_ref<const std::string&>());
            animationAssets(node);
            for (const auto& layer:member(node,"chunkLayers"))
                for (const auto& chunk:member(layer,"chunks")) file(root_,string(chunk,"asset"));
            for (const auto* field:{"asset","layout","style","overlayAsset","openAsset"})
                file(root_,string(node,field));
            for (const auto* component:{"sprite","door","audioSource","script","spawner"}) {
                const auto& definition=member(node,component);
                for (const auto* field:{"asset","overlayAsset","openAsset"}) file(root_,string(definition,field));
            }
            for (const auto& state:member(node,"states")) {
                animationAssets(state);
                for (const auto* component:{"sprite","audio"}) {
                    const auto& definition=member(state,component);
                    for (const auto* field:{"asset","overlayAsset"}) file(root_,string(definition,field));
                }
                for (const auto& action:member(state,"interaction")) {
                    if (string(action,"type")!="load_scene") continue;
                    sceneReference(string(action,"target"),string(action,"map"),string(action,"spawn"),
                        {{"object",string(node,"id")},{"field","states.interaction"},{"state",string(state,"id")},{"enabled",active}});
                }
            }
            for (const auto* event:{"on_interaction","on_enter"}) {
                const auto& actions=member(node,event);
                if (!actions.is_array()) continue;
                for (std::size_t index=0;index<actions.size();++index) {
                    const auto& action=actions.at(index);
                    if (string(action,"type")!="load_scene") continue;
                    sceneReference(string(action,"target"),string(action,"map"),string(action,"spawn"),
                                   {{"object",string(node,"id")},{"field",event},{"index",index},{"enabled",active}});
                }
            }
            if (active && !drafts_) script(node,scene);
            const auto prefab=resolve(root_,string(member(node,"spawner"),"asset"));
            if (!prefab.empty() && prefab.extension()==".prefab") {
                const auto data=Json::parse(assetText(prefab));
                const auto& object=member(data,"object");
                // Combat prefabs cannot contain a spawner or children.
                if (object.is_object() && !object.contains("spawner") && !object.contains("children"))
                    sceneNodes(Json::array({object}),scene,active && node.at("spawner").value("enabled",true));
            }
            if (sceneObjectType(node)=="Map2D" || sceneObjectType(node)=="TileMap2D") {
                const auto bound=resolve(root_,string(node,"mapFile"));
                remember(bound);
                if (!bound.empty()) recordReference("assets",pathString(bound.lexically_relative(root_)));
                const auto& source=mapTileSource(node);
                const auto external=resolve(root_,string(source,"asset"));
                const auto location=source.contains("tileGrid")?bound:external;
                const auto objectRoot=string(node,"objectAssetRoot");
                if (source.contains("tileGrid"))
                    tilesets(source.at("tileGrid"),bound.empty()?root_/"Assets/Map":bound.parent_path(),"tilesets");
                else if (!location.empty() && (location.extension()==".tmj" || location.extension()==".map")) {
                    const auto data=readJson(location);
                    if (location.extension()==".tmj" || string(data,"format")=="cnovels-map")
                        scanTiled(data,location,objectRoot.empty()?location.parent_path().parent_path():project_.asset(objectRoot));
                }
                tilesets(source,root_,"extraTilesets");
                tilesets(member(source,"mapAssetDraft"),root_,"extraTilesets");
            }
            sceneNodes(member(node,"children"),scene,active);
        }
    }

    void collect() {
        source_=pathString(project_.manifest.filename());
        for (const auto* key:{"pauseMenu","saveMenu","settingsMenu","historyMenu","endingsMenu"}) file(root_,string(project_.data,key));
        for (const auto& sound:novelDeliveryAssets(project_.data)) file(root_,sound);
        for (const auto& voice:novelAutoVoiceAssets(project_.data)) file(root_,voice);
        const auto cast=readProjectNovelCast(project_);
        for (const auto& [id,character]:cast.characters) {
            file(root_,character.avatar);
            file(root_,character.portrait);
            for (const auto& [sprite,portrait]:character.poses) {
                file(root_,sprite);
                file(root_,portrait);
            }
            for (const auto& [name,sprite]:character.expressions) file(root_,sprite);
        }
        if (const auto application=project_.data.find("application");application!=project_.data.end() && application->is_object())
            file(root_,string(*application,"icon"));
        if (const auto dependencies=project_.data.find("includeAssets");dependencies!=project_.data.end()) {
            if (!dependencies->is_array())
                issue("dependency.invalid",pathString(project_.manifest.filename()),"includeAssets must be an array of project files");
            else for (const auto& entry:*dependencies) {
                if (!entry.is_string()) {
                    issue("dependency.invalid",pathString(project_.manifest.filename()),"includeAssets entries must be project file paths");
                    continue;
                }
                const auto& path=entry.get_ref<const std::string&>();
                if (resolve(root_,path).empty()) issue("dependency.invalid",path,"includeAssets requires an existing project file");
                else file(root_,path);
            }
        }
        const auto& inventory=member(project_.data,"inventory");
        file(root_,string(inventory,"layout"));
        for (const auto& item:member(inventory,"items")) file(root_,string(item,"icon"));
        for (const auto& item:member(project_.data,"items")) {
            file(root_,string(item,"icon"));
            file(root_,string(item,"worldSprite"));
        }
        for (const auto& item:itemAssetPaths(project_)) file(root_,item);
        if (fs::is_regular_file(root_/"Assets/Fonts/Montserrat-Regular.ttf"))
            file(root_,"Assets/Fonts/Montserrat-Regular.ttf");
        const auto locales=root_/"Assets/Locales";
        if (fs::is_directory(locales)) {
            for (const auto& entry:fs::directory_iterator(locales)) {
                if (entry.path().extension()==".json") file(locales,pathString(entry.path().filename()));
            }
        }
        for (const auto& [id,value]:project_.data.at("scenes").items()) {
            const auto& path=value.get_ref<const std::string&>();
            file(root_,path);
            auto owner=std::exchange(source_,path);
            try {
                const auto scene=drafts_ && drafts_->scene?drafts_->scene(id):project_.readScene(id);
                file(root_,string(member(scene,"music"),"asset"));
                sceneReference(string(scene,"backgroundScene"),string(scene,"backgroundMap"),
                               string(scene,"backgroundSpawn"),{{"field","backgroundScene"}});
                if (const auto map=string(scene,"defaultMap");!map.empty())
                    sceneReference(id,map,{},{{"field","defaultMap"}});
                const auto& layers=member(member(scene,"gameScreen"),"layers");
                if (layers.is_array()) for (std::size_t row=0;row<layers.size();++row) {
                    const auto target=string(layers.at(row),"object");
                    if (target.empty()) continue;
                    incoming_["sceneObjects"][id][target].push_back({{"file",source_},{"field","gameScreen.layers"},{"index",row}});
                }
                sceneNodes(scene.at("objects"),id,scene.value("enabled",true));
                if (!drafts_ && scene.value("enabled",true))
                    if (const auto screen=readGameScreen(scene)) validateScreenMarkup(scene,*screen,id);
            } catch (const std::exception& error) {
                const auto reported=std::ranges::any_of(issues_,[&](const Json& issue) {
                    return issue.value("scene",std::string{})==id;
                });
                if (!reported) issue("scene.invalid",path,error.what());
            }
            source_=std::move(owner);
        }
    }

    void validateScreenMarkup(const Json& scene,const GameScreen& screen,const std::string& id) {
        const auto& nodes=scene.at("objects");
        std::set<std::string,std::less<>> checked;
        for (const auto& layer:screen.layers) {
            if (layer.kind!=ScreenLayerKind::Canvas) continue;
            const auto* node=findNode(nodes,layer.object);
            if (!node || !node->value("enabled",true)) continue;
            const auto path=string(*node,"asset");
            const auto resolved=resolve(root_,path);
            if (resolved.empty()) continue;
            const auto relative=pathString(resolved.lexically_relative(root_));
            if (!checked.insert(relative).second) continue;
            const auto actions=markupCanvasActions_.find(relative);
            if (actions==markupCanvasActions_.end()) continue;
            for (const auto& action:actions->second) {
                if (screen.containsCanvas(action.target)) continue;
                issue("game_screen.canvas_missing",relative,"Canvas is missing from Game Screen: "+action.target);
                auto& result=issues_.back();
                result["scene"]=id;
                result["object"]=layer.object;
                result["field"]=action.field;
                result["line"]=action.line;
            }
        }
    }
};

}

Json prepareProject(const Project& project,bool strictDependencies) {
    auto indexed=project;
    indexed.indexMapAssets();
    return Preparation(indexed,nullptr,strictDependencies).run();
}

Json projectReferenceIndex(const Project& project,const ProjectReferenceSources& sources) {
    return Preparation(project,&sources).referenceIndex();
}

}
