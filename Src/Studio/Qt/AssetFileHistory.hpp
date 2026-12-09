#pragma once

#include <filesystem>
#include <string_view>
#include <vector>

namespace cn::studio::qt {

class AssetFileHistory {
public:
    explicit AssetFileHistory(std::filesystem::path projectRoot);

    void createFolder(const std::filesystem::path& directory,const std::filesystem::path& name);
    void createFile(const std::filesystem::path& directory,const std::filesystem::path& name,std::string_view contents);
    bool rename(const std::filesystem::path& path,const std::filesystem::path& name);
    bool move(const std::filesystem::path& path,const std::filesystem::path& destination);
    bool erase(std::vector<std::filesystem::path> paths);
    bool drop(std::vector<std::filesystem::path> paths,const std::filesystem::path& directory);
    bool undo();
    bool redo();
    bool affects(const std::filesystem::path& path) const;
    bool canUndo() const { return cursor_>0; }
    bool canRedo() const { return cursor_<history_.size(); }

private:
    struct Move { std::filesystem::path from,to; };
    using Edit=std::vector<Move>;

    Move stageCreation(const std::filesystem::path& directory,const std::filesystem::path& name) const;
    std::filesystem::path stagingDirectory() const;
    void checkDirectory(const std::filesystem::path& path) const;
    void checkEditPath(const std::filesystem::path& path) const;
    void commit(Edit edit);
    void apply(const Edit& edit,bool reverse) const;

    std::filesystem::path root_,assets_,recovery_;
    std::vector<Edit> history_;
    std::size_t cursor_=0;
};

} // namespace cn::studio::qt
