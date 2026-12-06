#include "Core/ProjectDirectory.hpp"

#include <cstdlib>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>

#include <memory>
#endif

namespace cn {
namespace fs = std::filesystem;

#ifdef __APPLE__
fs::path userDocumentsDirectory();
#else
namespace {
#ifdef _WIN32
class ComApartment {
public:
    ComApartment() : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {
        if (FAILED(result_) && result_ != RPC_E_CHANGED_MODE) {
            throw std::runtime_error("Could not initialize COM to locate Documents");
        }
    }

    ~ComApartment() {
        if (SUCCEEDED(result_)) CoUninitialize();
    }

    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

private:
    HRESULT result_;
};

fs::path userDocumentsDirectory() {
    const ComApartment apartment;
    PWSTR path = nullptr;
    const auto result = SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DONT_VERIFY, nullptr, &path);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> documents(path, &CoTaskMemFree);
    if (FAILED(result) || !documents) return {};
    return fs::path(documents.get());
}
#else
fs::path userDocumentsDirectory() {
    const auto* home = std::getenv("HOME");
    if (!home || !*home) return {};
    return fs::path(home) / "Documents";
}
#endif
}
#endif

#ifndef __APPLE__
std::vector<fs::path> appKitRecentProjects() { return {}; }
#endif

fs::path defaultProjectsDirectory() {
    const auto documents = userDocumentsDirectory();
    if (!documents.is_absolute()) {
        throw std::runtime_error("Could not locate the user’s Documents directory");
    }
    return documents / "C-Novel-Projects";
}

fs::path ensureProjectsDirectory(const fs::path& directory) {
    fs::create_directories(directory);
    return directory;
}

}
