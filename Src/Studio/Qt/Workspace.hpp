#pragma once

#include "Studio/WorkspaceLayout.hpp"

#include <QString>
#include <QWidget>

#include <map>

class QMenu;
class QVBoxLayout;

namespace cn::studio::qt {

class Workspace final : public QWidget {
public:
    explicit Workspace(QWidget* parent=nullptr);

    enum class TabType { Document, Panel };
    void registerTab(std::string id, QString title, QWidget* content, TabType type=TabType::Document);
    void populatePanelMenu(QMenu& menu, std::function<void(const std::string&)> openPanel);
    bool isPanel(std::string_view id) const;
    void forgetTab(const std::string& id);
    void setTitle(const std::string& id, const QString& title);
    void restore(WorkspaceLayout layout);
    void open(const std::string& id, int group);
    void activate(const std::string& id);
    void move(const std::string& id, int target, DropZone zone, std::size_t index);
    void close(const std::vector<std::string>& ids);
    std::string focusedTab() const;
    const WorkspaceLayout& layout() const { return layout_; }

    std::function<void(const std::string&)> onActivate;
    std::function<void(const std::vector<std::string>&)> onClose;
    std::function<void()> onChange;

private:
    struct Tab {
        QString title;
        QWidget* content;
        TabType type;
    };

    QWidget* build(WorkspacePane& pane);
    void rebuild();
    void previewDrop(const QPoint& global);
    void dropTab(const std::string& id,const QPoint& global);
    void clearDropPreview();

    WorkspaceLayout layout_=WorkspaceLayout::defaults();
    std::map<std::string,Tab,std::less<>> tabs_;
    QVBoxLayout* container_;
    QWidget* body_=nullptr;
};

}
