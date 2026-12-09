#pragma once

#include "Core/Project.hpp"
#include "UI/ResponsiveUi.hpp"

#include <QWidget>

class QGraphicsScene;
class QPlainTextEdit;

namespace cn::studio::qt {

class UiEditor;

class AssetEditor final : public QWidget {
public:
    AssetEditor(fs::path file,const Project& project,QWidget* parent=nullptr,fs::path fallbackFont={});

    const fs::path path;
    bool dirty() const;
    void save();
    std::string source() const;
    bool canUndo() const;
    bool canRedo() const;
    void history(bool redo);
    void refreshUi();
    UiEditor* createUiView(const Project& project,const fs::path& fallbackFont,QWidget* parent);
    std::function<void()> changed;
    std::function<void()> playNovel;
    std::function<UiSources()> sourceOverrides;
    std::function<void(const fs::path&)> openStyle;

private:
    void preview();
    void drawNovel();

    fs::path root_;
    std::string saved_;
    QPlainTextEdit* source_;
    QGraphicsScene* preview_=nullptr;
    UiEditor* ui_=nullptr;
};

}
