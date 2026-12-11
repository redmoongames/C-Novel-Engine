#pragma once

#include "Core/Project.hpp"
#include "UI/ResponsiveUi.hpp"

#include <QWidget>
#include <optional>

class QGraphicsScene;
class QPlainTextEdit;

namespace cn::studio::qt {

class UiEditor;

class AssetEditor final : public QWidget {
public:
    AssetEditor(fs::path file,const Project& project,QWidget* parent=nullptr,fs::path fallbackFont={});

    const fs::path path;
    struct SaveDraft {
        std::string before,after;
    };
    bool dirty() const;
    void save();
    std::optional<SaveDraft> prepareSave() const;
    void markSaved(std::string content);
    std::string source() const;
    const std::string& baseSource() const { return saved_; }
    void replaceSource(const std::string& text);
    bool canUndo() const;
    bool canRedo() const;
    void history(bool redo);
    void refreshUi();
    UiEditor* createUiView(const Project& project,const fs::path& fallbackFont,QWidget* parent);
    void showNovelFrame(const fs::path& image);
    void showNovelMessage(const QString& message);
    void goToLine(int line);
    std::function<void()> changed;
    std::function<void()> playNovel;
    std::function<void(int,bool)> previewNovelLine;
    std::function<void(int)> editNovelDelivery;
    std::function<std::string()> chooseNovelAccent;
    std::function<UiSources()> sourceOverrides;
    std::function<void(const fs::path&)> openStyle;
    std::function<void(const fs::path&,const std::string&,const std::string&)> editStyle;

private:
    void preview();
    void drawNovel();

    fs::path root_, manifest_;
    std::string saved_;
    QPlainTextEdit* source_;
    QGraphicsScene* preview_=nullptr;
    UiEditor* ui_=nullptr;
};

}
