#pragma once

#include "Core/Project.hpp"

#include <array>
#include <map>

namespace cn::studio {

struct AssetPackage {
    fs::path directory;
    fs::path preview;
    std::string publisher, id, version, title, description, license;
    std::array<unsigned,3> revision{};
    unsigned itemCount = 0;
    bool bundled = false;
    std::map<std::string,std::vector<fs::path>,std::less<>> additions;

    std::string projectFolder() const;
};

struct AssetCatalog {
    std::vector<AssetPackage> packages;
    std::vector<std::string> errors;
};

enum class PackageState { Available, Imported, UpdateAvailable, Conflict };

AssetCatalog assetCatalog(const fs::path& bundled,const fs::path& local,std::string_view version={});
PackageState packageState(const Project& project, const AssetPackage& package);
// The Studio caller holds its project save lock for additive updates.
bool importAssetPackage(const Project& project, const AssetPackage& package);

}
