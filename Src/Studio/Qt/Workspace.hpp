#pragma once

#include "Studio/WorkspaceLayout.hpp"

#include <QString>
#include <QWidget>

#include <map>

class QMenu;
class QAction;
class QVBoxLayout;

namespace cn::studio::qt {

class Workspace final : public QWidget {
public:
    explicit Workspace(QWidget* parent=nullptr);
    ~Workspace() override;

    enum class TabType { Document, Panel };
    void registerTab(std::string id, QString title, QWidget* content, TabType type=TabType::Document);
    void populatePanelMenu(QMenu& menu, std::function<void(const std::string&)> openPanel);
    void setWindowActions(QList<QAction*> actions);
    bool isPanel(std::string_view id) const;
    void forgetTab(const std::string& id);
    void setTitle(const std::string& id, const QString& title, bool modified=false);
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
        bool modified=false;
    };

    QWidget* build(WorkspacePane& pane);
    void dock(const std::string& id);
    void detach(const std::string& id,const QPoint& global);
    void rebuild();
    void updateWindowTitle(int id);
    QWidget* dropSurface(const QPoint& global) const;
    void previewDrop(const QPoint& global);
    void dropTab(const std::string& id,const QPoint& global);
    void clearDropPreview();

    WorkspaceLayout layout_=WorkspaceLayout::defaults();
    std::map<std::string,Tab,std::less<>> tabs_;
    struct FloatingView {
        QWidget* window;
        QVBoxLayout* layout;
        QWidget* body=nullptr;
    };
    std::map<int,FloatingView> floating_;
    QList<QAction*> windowActions_;
    QVBoxLayout* container_;
    QWidget* body_=nullptr;
    bool rebuilding_=false;

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
};

}
