#include "Studio/AssetStore.hpp"
#include "Core/AssetPackage.hpp"
#include "Studio/ProjectSaveJournal.hpp"
#include "Core/ItemContainers.hpp"
#include "Core/Interface.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <random>

namespace cn::studio {
namespace {
constexpr auto packageFile = "package.json";
constexpr auto contentFolder = "Content";

bool validKey(std::string_view key) {
    return !key.empty() && key.size()<=80 && std::ranges::all_of(key,[](char c) {
        return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-';
    });
}

std::array<unsigned,3> parseVersion(std::string_view version) {
    std::array<unsigned,3> parsed{};
    for (std::size_t part=0;part<parsed.size();++part) {
        const auto separator=version.find('.');
        const auto component=version.substr(0,separator);
        const auto end=component.data()+component.size();
        const auto result=std::from_chars(component.data(),end,parsed[part]);
        const bool last=part+1==parsed.size();
        if (component.empty() || (component.size()>1 && component.front()=='0') ||
            result.ec!=std::errc{} || result.ptr!=end || (last!=(separator==std::string_view::npos)))
            throw std::runtime_error("Invalid asset package version");
        if (!last) version.remove_prefix(separator+1);
    }
    return parsed;
}

bool samePackageId(const Json& manifest,const AssetPackage& package) {
    return manifest.at("schema")==1 && manifest.at("publisher")==package.publisher &&
        manifest.at("id")==package.id;
}

fs::path updatePath(const fs::path& base,const fs::path& relative) {
    auto file=base;
    for (const auto& part:relative) {
        file/=part;
        if (fs::is_symlink(fs::symlink_status(file)))
            throw std::runtime_error("An asset package update cannot use a symbolic link: "+file.string());
    }
    return file;
}

bool isConstructionPackage(const AssetPackage& package) {
    return package.publisher==constructionPackage.publisher && package.id==constructionPackage.package;
}

AssetPackage readPackage(const fs::path& directory,bool bundled) {
    if (!fs::is_regular_file(fs::symlink_status(directory/packageFile)))
        throw std::runtime_error("Missing package.json");
    const auto manifest=readJson(directory/packageFile);
    if (manifest.at("schema")!=1) throw std::runtime_error("Unsupported asset package format");
    AssetPackage result;
    result.directory=directory;
    result.publisher=manifest.at("publisher");
    result.id=manifest.at("id");
    result.version=manifest.at("version");
    result.revision=parseVersion(result.version);
    result.title=manifest.at("title");
    result.description=manifest.at("description");
    result.license=manifest.at("license");
    result.itemCount=manifest.at("itemCount");
    result.bundled=bundled;
    if (!validKey(result.publisher) || !validKey(result.id) ||
        directory.filename()!=result.version || directory.parent_path().filename()!=result.id ||
        directory.parent_path().parent_path().filename()!=result.publisher ||
        result.title.empty() || result.itemCount==0)
        throw std::runtime_error("Invalid asset package identity");
    const auto content=directory/contentFolder;
    const auto preview=fs::path(manifest.at("preview").get<std::string>());
    result.preview=content/preview;
    if (preview.is_absolute() || !containsPath(content,result.preview) ||
        !fs::is_regular_file(fs::symlink_status(result.preview)) ||
        !fs::is_directory(fs::symlink_status(content)) ||
        !fs::is_regular_file(fs::symlink_status(directory/"LICENSE.txt")))
        throw std::runtime_error("Asset package is missing its content, preview or license");
    const auto additions=manifest.value("additions",Json::object());
    if (!additions.is_object()) throw std::runtime_error("Asset package additions must map versions to files");
    for (const auto& [version,files]:additions.items()) {
        if (parseVersion(version)>=result.revision || !files.is_array() || files.empty())
            throw std::runtime_error("Invalid asset package update from version "+version);
        std::set<fs::path> paths;
        for (const auto& file:files) {
            const auto name=file.get<std::string>();
            const fs::path relative(std::u8string(name.begin(),name.end()));
            if (relative.empty() || relative.has_root_path() || name.find('\\')!=std::string::npos ||
                relative==packageFile || relative=="LICENSE.txt" || std::ranges::any_of(relative,[](const auto& part){
                    return part.empty() || part=="." || part=="..";
                }) || !paths.insert(relative).second || !fs::is_regular_file(updatePath(content,relative)))
                throw std::runtime_error("Invalid asset package addition: "+name);
        }
        result.additions.emplace(version,std::vector<fs::path>(paths.begin(),paths.end()));
    }
    return result;
}

void updateAssetPackage(const Project& project,const AssetPackage& package,const fs::path& destination,
                        const std::string& manifest) {
    const auto installed=readText(destination/packageFile);
    const auto previous=Json::parse(installed);
    const auto version=previous.at("version").get<std::string>();
    const bool construction=isConstructionPackage(package);
    const auto additions=package.additions.find(version);
    const bool appendConstruction=construction && additions==package.additions.end();
    if (!samePackageId(previous,package) ||
        (additions==package.additions.end() && (!construction || parseVersion(version)>=package.revision)))
        throw std::runtime_error("The installed asset package changed. Refresh the catalog.");
    if (package.publisher==visualNovelPackage.publisher && package.id==visualNovelPackage.package)
        validateAssetComponent(previous,visualNovelPackage);
    const auto content=package.directory/contentFolder;
    std::vector<fs::path> files;
    if (construction) {
        validateAssetComponent(previous,constructionPackage);
        if (readText(package.directory/"LICENSE.txt")!=readText(updatePath(destination,"LICENSE.txt")))
            throw std::runtime_error("Construction update has a different license");
    }
    if (appendConstruction) {
        for (const auto& entry:fs::recursive_directory_iterator(content)) {
            const auto relative=entry.path().lexically_relative(content);
            const auto status=entry.symlink_status();
            if (fs::is_directory(status)) continue;
            if (!fs::is_regular_file(status) || relative==packageFile || relative=="LICENSE.txt")
                throw std::runtime_error("Invalid Construction update file: "+relative.generic_string());
            files.push_back(relative);
        }
    } else files=additions->second;
    ProjectSavePlan transaction;
    for (const auto& addition:files) {
        const auto file=updatePath(destination,addition);
        const auto status=fs::symlink_status(file);
        if (appendConstruction && fs::is_regular_file(status)) continue;
        auto contents=readText(updatePath(content,addition));
        if (fs::exists(status)) {
            if (!fs::is_regular_file(status) || readText(file)!=contents)
                throw std::runtime_error("The asset package update would replace a project file: "+
                                         file.lexically_relative(project.root()).generic_string());
            transaction.revisions.emplace(file,std::move(contents));
            continue;
        }
        transaction.newFiles.insert(file);
        transaction.writes.emplace(file,std::move(contents));
    }
    transaction.revisions.emplace(destination/packageFile,installed);
    transaction.writes.emplace(destination/packageFile,manifest);
    transaction.publishLast=destination/packageFile;
    stageProjectSave(project,transaction);
    replayProjectSaveJournal(project);
}

void scanPackages(const fs::path& root,bool bundled,std::string_view version,
                  std::map<std::string,AssetPackage>& chosen,std::vector<std::string>& errors) {
    if (!fs::is_directory(root)) return;
    const auto scan=[&](auto& self,const fs::path& directory,int level) -> void {
        for (const auto& entry : fs::directory_iterator(directory)) {
            if (!fs::is_directory(entry.symlink_status()) || entry.path().filename().string().starts_with('.')) continue;
            if (level<2) self(self,entry.path(),level+1);
            else {
                if (!version.empty() && entry.path().filename()!=version) continue;
                try {
                    auto package=readPackage(entry.path(),bundled);
                    const auto key=package.projectFolder();
                    const auto old=chosen.find(key);
                    if (old==chosen.end() || old->second.revision<package.revision)
                        chosen.insert_or_assign(key,std::move(package));
                } catch (const std::exception& failure) {
                    errors.push_back(entry.path().string()+": "+failure.what());
                }
            }
        }
    };
    scan(scan,root,0);
}

}

std::string AssetPackage::projectFolder() const {
    return "Assets/Asset-Store/"+publisher+"/"+id;
}

AssetCatalog assetCatalog(const fs::path& bundled,const fs::path& local,std::string_view version) {
    std::map<std::string,AssetPackage> chosen;
    AssetCatalog catalog;
    for (const auto& [root,builtIn] : {std::pair{bundled,true},std::pair{local,false}}) {
        if (root.empty()) continue;
        try { scanPackages(root,builtIn,version,chosen,catalog.errors); }
        catch (const std::exception& failure) { catalog.errors.push_back(failure.what()); }
    }
    for (auto& [key,package] : chosen) catalog.packages.push_back(std::move(package));
    return catalog;
}

PackageState packageState(const Project& project,const AssetPackage& package) {
    const auto destination=project.asset(package.projectFolder());
    const auto status=fs::symlink_status(destination);
    if (status.type()==fs::file_type::not_found) return PackageState::Available;
    if (!fs::is_directory(status) || !fs::is_regular_file(fs::symlink_status(destination/packageFile)))
        return PackageState::Conflict;
    try {
        const auto manifest=readJson(destination/packageFile);
        if (!samePackageId(manifest,package)) return PackageState::Conflict;
        const auto version=manifest.at("version").get<std::string>();
        if (isConstructionPackage(package)) {
            validateAssetComponent(manifest,constructionPackage);
            validateAssetComponent(readJson(package.directory/packageFile),constructionPackage);
            if (parseVersion(version)<package.revision) return PackageState::UpdateAvailable;
        }
        if (version==package.version) return PackageState::Imported;
        return package.additions.contains(version)?PackageState::UpdateAvailable:PackageState::Conflict;
    } catch (const std::exception&) {
        return PackageState::Conflict;
    }
}

bool importAssetPackage(const Project& project,const AssetPackage& package) {
    const auto source=readPackage(package.directory,package.bundled);
    if (source.publisher!=package.publisher || source.id!=package.id || source.version!=package.version)
        throw std::runtime_error("Asset package changed. Refresh the catalog.");
    const auto manifest=readText(source.directory/packageFile);
    const auto metadata=Json::parse(manifest);
    if (!samePackageId(metadata,source) || metadata.at("version")!=source.version)
        throw std::runtime_error("Asset package changed. Refresh the catalog.");
    if (source.publisher==visualNovelPackage.publisher && source.id==visualNovelPackage.package)
        validateAssetComponent(metadata,visualNovelPackage);
    if (source.publisher==achievementsPackage.publisher && source.id==achievementsPackage.package)
        validateAssetComponent(metadata,achievementsPackage);
    if (isConstructionPackage(source)) validateAssetComponent(metadata,constructionPackage);
    const auto state=packageState(project,source);
    if (state==PackageState::Imported) return false;
    if (state==PackageState::Conflict) throw std::runtime_error("The project already contains a different package in this folder");
    const auto destination=project.asset(source.projectFolder());
    if (state==PackageState::UpdateAvailable) {
        updateAssetPackage(project,source,destination,manifest);
        return true;
    }
    fs::create_directories(destination.parent_path());
    std::random_device random;
    const auto staging=destination.parent_path()/(".import-"+std::to_string(random())+"-"+std::to_string(random()));
    if (!fs::create_directory(staging)) throw std::runtime_error("Could not stage asset package");
    try {
        const auto content=source.directory/contentFolder;
        std::vector<std::string> itemFiles;
        for (const auto& entry : fs::recursive_directory_iterator(content)) {
            const auto target=staging/entry.path().lexically_relative(content);
            const auto status=entry.symlink_status();
            if (fs::is_directory(status)) fs::create_directory(target);
            else if (fs::is_regular_file(status)) {
                fs::copy_file(entry.path(),target);
                if (target.extension()==".item") itemFiles.push_back(target.lexically_relative(project.root()).generic_string());
            }
            else throw std::runtime_error("The asset package contains a symbolic link or unsupported file");
        }
        if (!itemFiles.empty()) {
            std::ranges::sort(itemFiles);
            auto catalog=readContainerCatalog(project);
            for (const auto& file:itemFiles) {
                auto [id,item]=readItemAsset(project,file);
                if (!catalog.items.emplace(id,std::move(item)).second)
                    throw std::runtime_error("Duplicate Item ID: "+id+" in package "+source.title);
            }
        }
        if (source.publisher==containerWorldPackage.publisher && source.id==containerWorldPackage.package) {
            validateAssetComponent(metadata,containerWorldPackage);
            const auto layout=uiDocument(staging/"transfer.ui",UiRole::Rpg);
            if (layout.version!=2 || !layout.modal)
                throw std::runtime_error("Container World requires a modal version 2 transfer.ui Canvas");
        }
        fs::copy_file(source.directory/"LICENSE.txt",staging/"LICENSE.txt");
        if (fs::exists(fs::symlink_status(staging/packageFile)))
            throw std::runtime_error("Package content cannot contain its own package.json at the root");
        writeText(staging/packageFile,manifest);
        fs::rename(staging,destination);
    } catch (...) {
        std::error_code cleanup;
        fs::remove_all(staging,cleanup);
        throw;
    }
    return true;
}

}
