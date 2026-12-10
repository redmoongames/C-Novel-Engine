#include "Studio/Qt/StudioComponentFiles.hpp"
#include "Core/SceneAsset.hpp"
#include "Studio/Qt/StudioWindow.hpp"
#include "Studio/SceneEditing.hpp"
#include "Studio/HierarchyEditing.hpp"

#include <QDomDocument>
#include <QFileDialog>
#include <QStatusBar>
#include <QUuid>

namespace cn::studio::qt {
namespace {
constexpr auto mapSuffix=".map2d.json";
constexpr auto canvasSuffix=".canvas.json";
QString pathString(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }

std::string descriptorType(const fs::path& file) {
    const auto name=file.filename().generic_string();
    if (name.ends_with(mapSuffix)) return "Map2D";
    if (name.ends_with(canvasSuffix)) return "Interface";
    return {};
}

bool insideAssets(const Project& project,const fs::path& path) {
    return containsPath(project.root()/"Assets",path);
}

fs::path utf8Path(std::string_view text) { return fs::path(std::u8string(text.begin(),text.end())); }

fs::path pickStorageFile(QWidget* parent,const fs::path& suggested,QString filter,std::string_view suffix) {
    const auto chosen=QFileDialog::getSaveFileName(parent,QObject::tr("Выбрать файл для сохранения"),pathString(suggested),
        filter,nullptr,QFileDialog::DontUseNativeDialog|QFileDialog::DontConfirmOverwrite);
    if (chosen.isEmpty()) return {};
    fs::path path(chosen.toStdU16String());
    if (!path.filename().generic_string().ends_with(suffix)) path+=suffix;
    return path;
}

fs::path uniqueFile(const fs::path& folder,const fs::path& name,std::string_view suffix) {
    const auto base=name.generic_string().substr(0,name.generic_string().size()-suffix.size());
    auto file=folder/name;
    for (unsigned index=1;fs::exists(fs::symlink_status(file));++index)
        file=folder/utf8Path(base+"-"+std::to_string(index)+std::string(suffix));
    return file;
}

fs::path importAssetFile(const Project& project,const fs::path& source,const fs::path& folder,std::string_view suffix) {
    if (insideAssets(project,source)) return source;
    const auto destination=uniqueFile(project.asset(folder.generic_string()),source.filename(),suffix);
    fs::create_directories(destination.parent_path());
    fs::copy_file(source,destination);
    return destination;
}

std::string primaryAsset(const Json& node) {
    return sceneObjectType(node)=="Map2D"?mapTileSource(node).value("asset",std::string{}):node.value("asset",std::string{});
}

bool validPrimary(const Json& node,const fs::path& file) {
    if (sceneObjectType(node)=="Map2D") {
        if (mapTileSource(node).contains("roomLayout")) return file.filename().generic_string().ends_with(".room-kit.json");
        return file.extension()==".map" || file.extension()==".tmj";
    }
    return file.extension()==".ui" || file.extension()==".rml";
}

Json portableObject(const Project& project,Json node,const Json& scene,const UiSources& uiDrafts) {
    node.erase("storageAsset");
    const auto type=sceneObjectType(node);
    const auto id=node.at("id").get<std::string>();
    const auto asset=primaryAsset(node);
    if (type=="Map2D") mapTileSource(node).erase(mapAssetDraftField);
    Json data={{"schema",1},{"component",type},{"object",std::move(node)}};
    if (type=="Map2D" && scene.contains("editorFolders"))
        for (const auto& [key,folder]:scene.at("editorFolders").items())
            if (folder.at("owner")==id) data["editorFolders"][key]=folder;
    if (!asset.empty() && validPrimary(data.at("object"),utf8Path(asset)) && fs::is_regular_file(project.asset(asset))) {
        const auto file=project.asset(asset);
        const auto draft=uiDrafts.find(file);
        data["primary"]={{"path",asset},{"source",draft==uiDrafts.end()?readText(file):draft->second}};
    }
    return data;
}

class FileCheck {
public:
    explicit FileCheck(const Project& project):project_(project) {}

    void scan(const Json& node) {
        for (const auto* key:{"asset","layout","openAsset","overlayAsset","storageAsset"})
            if (const auto value=node.find(key);value!=node.end() && value->is_string()) relative(*value,project_.root());
        if (node.contains("mapFile") && !node.contains("tileGrid") && !mapTileSource(node).contains("asset"))
            relative(node.at("mapFile"),project_.root());
        for (const auto* key:{"sprite","audioSource","script","prefab"})
            if (const auto item=node.find(key);item!=node.end() && item->is_object()) scan(*item);
        for (const auto& atlas:node.value("extraTilesets",Json::array())) relative(atlas.value("source",std::string{}),project_.root());
    }

    std::vector<std::string> result() const { return {missing_.begin(),missing_.end()}; }

private:
    void relative(const std::string& reference,const fs::path& base) {
        if (reference.empty() || reference.starts_with('#') || reference.starts_with("data:") || reference.find("://")!=std::string::npos) return;
        const fs::path relativePath=utf8Path(reference);
        const auto path=((relativePath.begin()!=relativePath.end() && *relativePath.begin()=="Assets"?project_.root():base)/relativePath).lexically_normal();
        if (!containsPath(project_.root(),path)) { missing_.insert(reference); return; }
        if (!visited_.insert(path).second) return;
        if (!fs::is_regular_file(path)) { missing_.insert(path.lexically_relative(project_.root()).generic_string()); return; }
        const auto suffix=path.extension();
        try {
            if (suffix==".tmj" || suffix==".map") {
                const auto data=readJson(path);
                for (const auto& tileset:data.value("tilesets",Json::array())) {
                    relative(tileset.value("source",std::string{}),path.parent_path());
                    relative(tileset.value("image",std::string{}),path.parent_path());
                }
                scan(data.value("tileContent",Json::object()));
            } else if (suffix==".tsj") {
                const auto tileset=readJson(path);
                relative(tileset.value("image",std::string{}),path.parent_path());
                for (const auto& tile:tileset.value("tiles",Json::array()))
                    relative(tile.value("image",std::string{}),path.parent_path());
            } else if (suffix==".furniture") {
                for (const auto& view:readJson(path).value("views",Json::object())) relative(view.value("image",std::string{}),path.parent_path());
            } else if (suffix==".ui" || suffix==".rml") {
                QDomDocument document;
                if (!document.setContent(QString::fromStdString(readText(path)))) return;
                const auto visit=[&](auto& self,QDomElement element)->void {
                    for (const auto* attr:{"src","href"}) relative(element.attribute(QString::fromLatin1(attr)).toStdString(),path.parent_path());
                    for (auto child=element.firstChildElement();!child.isNull();child=child.nextSiblingElement()) self(self,child);
                };
                visit(visit,document.documentElement());
            } else if (path.filename().generic_string().ends_with(".room-kit.json")) {
                const auto room=readJson(path);
                const auto visit=[&](auto& self,const Json& item)->void {
                    if (item.is_object() || item.is_array()) for (const auto& child:item) self(self,child);
                    if (!item.is_string()) return;
                    const auto& text=item.get_ref<const std::string&>();
                    if (text.ends_with(".tsj") || text.ends_with(".png") || text.ends_with(".furniture")) relative(text,path.parent_path());
                };
                visit(visit,room);
            }
        } catch (const std::exception&) {}
    }

    const Project& project_;
    std::set<fs::path> visited_;
    std::set<std::string> missing_;
};
}

bool isSceneComponentFile(const fs::path& file) {
    const auto suffix=file.extension();
    return suffix==".scene" || suffix==".map" || suffix==".tmj" || suffix==".ui" || suffix==".rml" || !descriptorType(file).empty();
}

std::vector<std::string> missingComponentFiles(const Project& project,const Json& node) {
    FileCheck check(project);
    check.scan(node);
    if (sceneObjectType(node)=="Map2D" && &mapTileSource(node)!=&node) check.scan(mapTileSource(node));
    return check.result();
}

void StudioWindow::storeComponentAs(std::string selection) {
    if (!project_ || !document_) return;
    const auto* node=findNode(document_->data.at("objects"),selection);
    const bool scene=selection=="scene";
    if (!scene && (!node || !sceneRoot(*node))) return;
    const bool map=node && sceneObjectType(*node)=="Map2D";
    const auto suggestion=scene?document_->path:map?project_->asset(nextMapFile(*project_,document_->data)):
        project_->root()/"Assets/Components/Canvas.canvas.json";
    const auto suffix=scene?".scene":map?".map":canvasSuffix;
    const auto filter=scene?tr("Сцена C-Novel (*.scene)"):map?tr("Карта C-Novel (*.map)"):tr("Canvas C-Novel (*.canvas.json)");
    const auto file=pickStorageFile(this,suggestion,filter,suffix);
    if (file.empty()) return;
    if (!insideAssets(*project_,file)) throw std::runtime_error("Выберите файл внутри Assets");
    const auto relative=file.lexically_relative(project_->root()).generic_string();
    if (scene && file==document_->path) { saveScene(); return; }
    if (fs::exists(fs::symlink_status(file)) && (scene || node->value(map?"mapFile":"storageAsset",std::string{})!=relative))
        throw std::runtime_error("Выберите свободное имя файла");
    if (map) {
        saveMapAsset(*project_,*node);
        const auto stored=fs::exists(file)?readMapFile(*project_,relative):Json{};
        Json aliases;
        auto resource=mapFileData(*node,document_->data,stored.is_null()?nullptr:&stored,&aliases);
        if (stored.is_null()) {
            const auto preserveId=node->value("mapFile","")==relative && node->contains("mapAssetId");
            resource["assetId"]=preserveId?node->at("mapAssetId").get<std::string>():newMapAssetId();
        }
        writeJson(file,resource);
        document_->change([&](Json& data) {
            auto& target=*findNode(data.at("objects"),selection);
            target["mapFile"]=relative;
            if (resource.contains("assetId")) target["mapAssetId"]=resource.at("assetId");
            else target.erase("mapAssetId");
            target["mapObjectScope"]=target.value("mapObjectScope",false);
            if (aliases.empty()) target.erase("mapObjectAliases");
            else target["mapObjectAliases"]=std::move(aliases);
            target.erase(mapFileDraftField);
            normalizeMapSource(target);
            target.erase("storageAsset");
        });
        refreshInspector();
        draftSave_.start();
    } else if (!scene) {
        writeJson(file,portableObject(*project_,*node,document_->data,uiSourceOverrides()));
        document_->change([&](Json& data){ (*findNode(data.at("objects"),selection))["storageAsset"]=relative; });
        refreshInspector();
        draftSave_.start();
    } else {
        auto data=document_->data;
        saveSceneAssets(data,writeJson,&document_->savedData());
        writeJson(file,encodeSceneAsset(data));
        updateSceneFile(sceneId_,relative);
        loadMapAssetDrafts(*project_,data);
        document_->rebaseCurrent(std::move(data));
        document_->retainExistingSelection();
        document_->bindSavedFile(file);
        clearDraft(sceneId_);
        refreshInspector();
    }
    statusBar()->showMessage(tr("Сохранено в ассетах"),3500);
}

void StudioWindow::updateSceneFile(const std::string& id,const std::string& path) {
    auto manifest=readJson(project_->manifest);
    manifest["scenes"][id]=path;
    writeJson(project_->manifest,manifest);
    project_->data=std::move(manifest);
    rebuildSceneMenu();
}

void StudioWindow::saveComponentFiles(const Json& scene,const JsonWriter& write) {
    const auto drafts=uiSourceOverrides();
    const auto save=[&](auto& self,const Json& nodes)->void {
        for (const auto& node:nodes) {
            const auto binding=node.value("storageAsset",std::string{});
            if (sceneRoot(node) && !binding.empty()) {
                const auto file=project_->asset(binding);
                if (fs::is_regular_file(file) && descriptorType(file)==sceneObjectType(node))
                    write(file,portableObject(*project_,node,scene,drafts));
            }
            if (node.contains("children")) self(self,node.at("children"));
        }
    };
    save(save,scene.at("objects"));
}

void StudioWindow::importComponentFile(const fs::path& source) {
    if (!project_ || !isSceneComponentFile(source)) return;
    if (source.extension()==".scene") {
        for (const auto& [id,file]:project_->data.at("scenes").items())
            if (fs::weakly_canonical(project_->asset(file.get<std::string>()))==fs::weakly_canonical(source)) { openScene(id); return; }
        auto scene=readJson(source);
        auto decoded=scene;
        decodeSceneAsset(decoded);
        if (!decoded.at("objects").is_array()) throw std::runtime_error("Неверный формат сцены");
        const auto base=scene.at("id").get<std::string>();
        if (base.empty()) throw std::runtime_error("У сцены отсутствует ID");
        auto id=base;
        for (unsigned suffix=1;project_->data.at("scenes").contains(id);++suffix) id=base+"-"+std::to_string(suffix);
        scene["id"]=id;
        const auto file=uniqueFile(project_->asset("Assets/Scenes"),source.filename(),".scene");
        writeJson(file,scene);
        updateSceneFile(id,file.lexically_relative(project_->root()).generic_string());
        openScene(id);
        return;
    }
    if (!document_) throw std::runtime_error("Откройте сцену для добавления компонента");
    const auto type=descriptorType(source);
    Json node,folders=Json::object();
    auto mapData=source.extension()==".map"?readJson(source):Json::object();
    if (isMapFile(mapData)) {
        auto file=source;
        if (!insideAssets(*project_,source)) {
            file=uniqueFile(project_->asset("Assets/Map"),source.filename(),".map");
            mapData["assetId"]=newMapAssetId();
            writeJson(file,mapData);
        }
        const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        addMapInstance(*project_,*document_,id,file.lexically_relative(project_->root()).generic_string());
        document_->selectObject(id);
        refreshMap();
        selectObject(id);
        return;
    } else if (!type.empty()) {
        const auto data=readJson(source);
        if (data.value("schema",0)!=1 || data.value("component",std::string{})!=type || sceneObjectType(data.at("object"))!=type)
            throw std::runtime_error("Неверный файл компонента");
        node=data.at("object");
        folders=data.value("editorFolders",Json::object());
        if (const auto primary=data.find("primary");primary!=data.end()) {
            const auto path=primary->at("path").get<std::string>();
            const auto destination=project_->asset(path);
            if (path==primaryAsset(node) && validPrimary(node,destination) && insideAssets(*project_,destination) &&
                !fs::exists(fs::symlink_status(destination)))
                writeText(destination,primary->at("source").get_ref<const std::string&>());
        }
        if (type=="Map2D") {
            normalizeMapSource(node);
            node.erase("storageAsset");
            assignNewMapFile(*project_,document_->data,node);
        } else {
            auto file=importAssetFile(*project_,source,"Assets/Components",canvasSuffix);
            auto binding=file.lexically_relative(project_->root()).generic_string();
            const auto bound=[&](const Json& scene) {
                return std::ranges::any_of(scene.at("objects"),[&](const auto& item){ return item.value("storageAsset",std::string{})==binding; });
            };
            for (const auto& [id,asset]:project_->data.at("scenes").items()) {
                const auto open=documents_.find(id);
                if (open==documents_.end() && !fs::is_regular_file(project_->asset(asset))) continue;
                if (!(open!=documents_.end()?bound(open->second.document.data):bound(readJson(project_->asset(asset))))) continue;
                const auto copy=uniqueFile(file.parent_path(),file.filename(),canvasSuffix);
                fs::copy_file(file,copy);
                binding=copy.lexically_relative(project_->root()).generic_string();
                break;
            }
            node["storageAsset"]=binding;
        }
    } else {
        const auto suffix=source.extension().generic_string();
        const bool map=suffix==".map"||suffix==".tmj";
        const auto file=importAssetFile(*project_,source,map?"Assets/Map":"Assets/UI",suffix);
        node={{"id",QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString()},
              {"type",map?"Map2D":"Interface"},{"name",pathString(source.stem()).toStdString()},
              {"asset",file.lexically_relative(project_->root()).generic_string()}};
        if (map) assignNewMapFile(*project_,document_->data,node);
    }
    const auto id=importSceneComponent(*project_,*document_,std::move(node),folders);
    document_->selectObject(id);
    refreshMap();
    selectObject(id);
}

}
