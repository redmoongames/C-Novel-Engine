#include "Studio/AssetStore.hpp"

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

bool samePackage(const Json& manifest,const AssetPackage& package) {
    return manifest.at("schema")==1 && manifest.at("publisher")==package.publisher &&
        manifest.at("id")==package.id && manifest.at("version")==package.version;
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
    return result;
}

void scanPackages(const fs::path& root,bool bundled,
                  std::map<std::string,AssetPackage>& chosen,std::vector<std::string>& errors) {
    if (!fs::is_directory(root)) return;
    const auto scan=[&](auto& self,const fs::path& directory,int level) -> void {
        for (const auto& entry : fs::directory_iterator(directory)) {
            if (!fs::is_directory(entry.symlink_status()) || entry.path().filename().string().starts_with('.')) continue;
            if (level<2) self(self,entry.path(),level+1);
            else {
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

AssetCatalog assetCatalog(const fs::path& bundled,const fs::path& local) {
    std::map<std::string,AssetPackage> chosen;
    AssetCatalog catalog;
    for (const auto& [root,builtIn] : {std::pair{bundled,true},std::pair{local,false}}) {
        if (root.empty()) continue;
        try { scanPackages(root,builtIn,chosen,catalog.errors); }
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
        return samePackage(readJson(destination/packageFile),package)?PackageState::Imported:PackageState::Conflict;
    } catch (const std::exception&) {
        return PackageState::Conflict;
    }
}

bool importAssetPackage(const Project& project,const AssetPackage& package) {
    const auto source=readPackage(package.directory,package.bundled);
    if (source.publisher!=package.publisher || source.id!=package.id || source.version!=package.version)
        throw std::runtime_error("Asset package changed. Refresh the catalog.");
    const auto state=packageState(project,package);
    if (state==PackageState::Imported) return false;
    if (state==PackageState::Conflict) throw std::runtime_error("The project already contains a different package in this folder");
    const auto destination=project.asset(package.projectFolder());
    fs::create_directories(destination.parent_path());
    std::random_device random;
    const auto staging=destination.parent_path()/(".import-"+std::to_string(random())+"-"+std::to_string(random()));
    if (!fs::create_directory(staging)) throw std::runtime_error("Could not stage asset package");
    try {
        const auto content=source.directory/contentFolder;
        for (const auto& entry : fs::recursive_directory_iterator(content)) {
            const auto target=staging/entry.path().lexically_relative(content);
            const auto status=entry.symlink_status();
            if (fs::is_directory(status)) fs::create_directory(target);
            else if (fs::is_regular_file(status)) fs::copy_file(entry.path(),target);
            else throw std::runtime_error("The asset package contains a symbolic link or unsupported file");
        }
        fs::copy_file(source.directory/"LICENSE.txt",staging/"LICENSE.txt");
        fs::copy_file(source.directory/packageFile,staging/packageFile);
        fs::rename(staging,destination);
    } catch (...) {
        std::error_code cleanup;
        fs::remove_all(staging,cleanup);
        throw;
    }
    return true;
}

}
