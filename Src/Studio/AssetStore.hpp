#pragma once

#include "Core/Project.hpp"

#include <array>

namespace cn::studio {

struct AssetPackage {
    fs::path directory;
    fs::path preview;
    std::string publisher, id, version, title, description, license;
    std::array<unsigned,3> revision{};
    unsigned itemCount = 0;
    bool bundled = false;

    std::string projectFolder() const;
};

struct AssetCatalog {
    std::vector<AssetPackage> packages;
    std::vector<std::string> errors;
};

enum class PackageState { Available, Imported, Conflict };

AssetCatalog assetCatalog(const fs::path& bundled, const fs::path& local);
PackageState packageState(const Project& project, const AssetPackage& package);
bool importAssetPackage(const Project& project, const AssetPackage& package);

}
