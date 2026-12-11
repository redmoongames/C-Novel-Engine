#include "Studio/Qt/AssetFileHistory.hpp"
#include "Core/Project.hpp"

#include <QDir>
#include <QString>
#include <QUuid>

#include <algorithm>
#include <set>
#include <stdexcept>

#ifdef Q_OS_MACOS
#include <stdio.h>
#elif defined(Q_OS_WIN)
#include <qt_windows.h>
#elif defined(Q_OS_LINUX)
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace cn::studio::qt {
namespace {
QString text(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }

bool within(const fs::path& root,const fs::path& path) {
    const auto relative=path.lexically_relative(root);
    return !relative.empty() && *relative.begin()!="..";
}

bool present(const fs::path& path) { return fs::exists(fs::symlink_status(path)); }

void checkName(const fs::path& name) {
    if (!Project::validFolderName(name)) throw std::runtime_error("Недопустимое имя файла или папки");
}

fs::path uniqueName() { return QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString(); }

bool caseChange(const fs::path& from,const fs::path& to) {
    return from!=to && from.parent_path()==to.parent_path() &&
        text(from.filename()).compare(text(to.filename()),Qt::CaseInsensitive)==0 &&
        fs::equivalent(from,to) && !fs::is_symlink(fs::symlink_status(from));
}

void moveExclusive(const fs::path& from,const fs::path& to) {
#ifdef Q_OS_MACOS
    const bool moved=::renamex_np(from.c_str(),to.c_str(),RENAME_EXCL)==0;
#elif defined(Q_OS_WIN)
    const bool moved=::MoveFileExW(from.c_str(),to.c_str(),0)!=0;
#elif defined(Q_OS_LINUX) && defined(SYS_renameat2)
    const bool moved=::syscall(SYS_renameat2,AT_FDCWD,from.c_str(),AT_FDCWD,to.c_str(),RENAME_NOREPLACE)==0;
#else
    const bool moved=QDir().rename(text(from),text(to));
#endif
    if (!moved) throw std::runtime_error("Не удалось переместить: "+from.string()+" → "+to.string());
}

void moveEntry(const fs::path& from,const fs::path& to) {
    if (!present(to) || !caseChange(from,to)) {
        moveExclusive(from,to);
        return;
    }

    const auto temporary=from.parent_path()/(".cnovel-rename-"+uniqueName().string());
    moveExclusive(from,temporary);
    try { moveExclusive(temporary,to); }
    catch (...) {
        moveExclusive(temporary,from);
        throw;
    }
}

std::vector<fs::path> topLevel(std::vector<fs::path> paths) {
    for (auto& path : paths) path=path.lexically_normal();
    std::ranges::sort(paths);
    std::vector<fs::path> result;
    for (auto& path : paths)
        if (std::ranges::none_of(result,[&](const auto& parent){ return within(parent,path); }))
            result.push_back(std::move(path));
    return result;
}
} // namespace

AssetFileHistory::AssetFileHistory(fs::path projectRoot)
    :root_(std::move(projectRoot).lexically_normal()),assets_(root_/"Assets"),
     recovery_(root_/".cnovels"/"asset-history") {}

fs::path AssetFileHistory::stagingDirectory() const {
    if (!containsPath(root_,recovery_) || containsPath(assets_,recovery_))
        throw std::runtime_error("Недопустимый путь к папке истории ассетов");
    fs::create_directories(recovery_);
    const auto stage=recovery_/uniqueName();
    if (!fs::create_directory(stage)) throw std::runtime_error("Не удалось подготовить историю ассетов");
    return stage;
}

void AssetFileHistory::checkDirectory(const fs::path& path) const {
    if (!within(assets_,path) || !containsPath(root_,assets_) ||
        !containsPath(assets_,path) || !fs::is_directory(path))
        throw std::runtime_error("Выберите папку в ассетах текущего проекта");
}

void AssetFileHistory::checkEditPath(const fs::path& path) const {
    if (path==assets_) throw std::runtime_error("Корневую папку Assets нельзя изменить");
    checkDirectory(path.parent_path());
}

AssetFileHistory::Move AssetFileHistory::stageCreation(const fs::path& directory,const fs::path& name) const {
    checkName(name);
    checkDirectory(directory);
    const auto destination=directory/name;
    if (present(destination)) throw std::runtime_error("Это имя уже занято: "+destination.string());
    return {stagingDirectory()/name,destination};
}

void AssetFileHistory::createFolder(const fs::path& directory,const fs::path& name) {
    createFolder(directory,name,{});
}

void AssetFileHistory::createFolder(const fs::path& directory,const fs::path& name,
                                   const std::map<fs::path,std::string>& files) {
    const auto folder=stageFolder(directory,name,files);
    try { commit({{folder.archive,folder.visible}}); }
    catch (...) {
        std::error_code cleanup;
        fs::remove_all(folder.archive.parent_path(),cleanup);
        throw;
    }
}

AssetFileHistory::StagedFolder AssetFileHistory::stageFolder(const fs::path& directory,const fs::path& name,
                                                            const std::map<fs::path,std::string>& files) const {
    for (const auto& [file,contents]:files) checkName(file);
    const auto move=stageCreation(directory,name);
    try {
        fs::create_directory(move.from);
        for (const auto& [file,contents]:files) writeText(move.from/file,contents);
    } catch (...) {
        std::error_code cleanup;
        fs::remove_all(move.from.parent_path(),cleanup);
        throw;
    }
    return {move.from,move.to};
}

void AssetFileHistory::showFolder(const StagedFolder& folder,bool visible) const {
    apply({{folder.archive,folder.visible}},!visible);
}

void AssetFileHistory::createFile(const fs::path& directory,const fs::path& name,std::string_view contents) {
    const auto move=stageCreation(directory,name);
    writeText(move.from,contents);
    commit({move});
}

bool AssetFileHistory::rename(const fs::path& path,const fs::path& name) {
    checkName(name);
    return move(path,path.parent_path()/name);
}

bool AssetFileHistory::move(const fs::path& path,const fs::path& destination) {
    checkName(destination.filename());
    checkEditPath(path);
    checkEditPath(destination);
    if (path==destination) return false;
    commit({{path,destination}});
    return true;
}

bool AssetFileHistory::erase(std::vector<fs::path> paths) {
    paths=topLevel(std::move(paths));
    if (paths.empty()) return false;
    for (const auto& path : paths) checkEditPath(path);
    const auto stage=stagingDirectory();
    Edit edit;
    for (const auto& path : paths) {
        const auto slot=stage/std::to_string(edit.size());
        fs::create_directory(slot);
        edit.push_back({path,slot/path.filename()});
    }
    commit(std::move(edit));
    return true;
}

bool AssetFileHistory::drop(std::vector<fs::path> paths,const fs::path& directory) {
    checkDirectory(directory);
    Edit edit;
    std::set<fs::path> destinations;
    for (const auto& path : topLevel(std::move(paths))) {
        const auto destination=directory/path.filename();
        if (path==destination) continue;
        if (present(destination) || !destinations.insert(destination).second)
            throw std::runtime_error("Это имя уже занято: "+destination.string());
        if (within(assets_,path)) {
            checkEditPath(path);
            if (containsPath(path,directory)) throw std::runtime_error("Нельзя переместить папку внутрь себя");
        } else if (containsPath(path,directory) || containsPath(path,recovery_)) {
            throw std::runtime_error("Нельзя импортировать папку внутрь себя");
        }
        edit.push_back({path,destination});
    }
    fs::path stage;
    for (auto& move : edit) {
        if (within(assets_,move.from)) continue;
        if (stage.empty()) stage=stagingDirectory();
        const auto staged=stage/move.from.filename();
        fs::copy(move.from,staged,fs::copy_options::recursive|fs::copy_options::copy_symlinks);
        move.from=staged;
    }
    if (edit.empty()) return false;
    commit(std::move(edit));
    return true;
}

void AssetFileHistory::apply(const Edit& edit,bool reverse) const {
    Edit moves;
    if (reverse) {
        for (auto it=edit.rbegin();it!=edit.rend();++it) moves.push_back({it->to,it->from});
    } else moves=edit;

    for (const auto& [from,to] : moves) {
        for (const auto& path : {from,to}) {
            if (within(assets_,path)) checkEditPath(path);
            else if (!within(recovery_,path) || !containsPath(root_,recovery_) ||
                     !containsPath(recovery_,path.parent_path()) || !fs::is_directory(path.parent_path()))
                throw std::runtime_error("Папка истории ассетов недоступна");
        }
        if (!present(from)) throw std::runtime_error("Файл или папка не найдены: "+from.string());
        if (present(to) && !caseChange(from,to)) throw std::runtime_error("Это имя уже занято: "+to.string());
    }
    std::size_t applied=0;
    try {
        for (const auto& [from,to] : moves) {
            moveEntry(from,to);
            ++applied;
        }
    } catch (...) {
        while (applied>0) {
            const auto& [from,to]=moves[--applied];
            moveEntry(to,from);
        }
        throw;
    }
}

void AssetFileHistory::commit(Edit edit) {
    history_.reserve(cursor_+1);
    apply(edit,false);
    history_.resize(cursor_);
    history_.push_back(std::move(edit));
    ++cursor_;
}

bool AssetFileHistory::undo() {
    if (!canUndo()) return false;
    apply(history_[cursor_-1],true);
    --cursor_;
    return true;
}

bool AssetFileHistory::redo() {
    if (!canRedo()) return false;
    apply(history_[cursor_],false);
    ++cursor_;
    return true;
}

bool AssetFileHistory::affects(const fs::path& path) const {
    return std::ranges::any_of(history_,[&](const Edit& edit){
        return std::ranges::any_of(edit,[&](const Move& move){
            return within(move.from,path) || within(move.to,path);
        });
    });
}

} // namespace cn::studio::qt
