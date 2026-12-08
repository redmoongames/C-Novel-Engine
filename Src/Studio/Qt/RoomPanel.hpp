#pragma once

#include "Core/Rooms.hpp"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QSpinBox;

namespace cn::studio::qt {

class RoomPanel final : public QWidget {
public:
    enum Mode { Plan, Finish, Furniture };
    enum Tool { Brush, Rectangle, Erase, Opening, Stone };
    explicit RoomPanel(QWidget* parent=nullptr);
    void showRoom(const Project* project,const Json* node,const std::optional<RoomCell>& wall,
                  const std::string& zone,std::size_t conflicts,std::size_t orphaned);
    void inspectKit(const Project& project,const std::string& path);
    Mode mode() const;
    Tool tool() const;
    bool manual() const;
    void setMode(Mode mode);
    std::string zone() const;
    std::string furnitureAsset() const;
    bool sameFurnitureKind(const std::string& asset) const;
    std::function<void(const std::string&,const Json&)> onEdit;
    std::function<void()> onNewZone, onTiles, onReplace, onPlace, onNewRoom;
    std::function<void()> onTargetChanged, onModeChanged;
private:
    void updatePage();
    void updateStyles();
    void setKit(const Project& project,const std::string& path);
    QWidget *editor_, *planPage_, *finishPage_, *furniturePage_;
    QLabel *hint_, *grid_;
    QComboBox *mode_, *tool_, *zones_, *floor_, *wall_, *floorTrim_, *wallTrim_, *ceilingTrim_, *furniture_, *styles_;
    QSpinBox* height_;
    QCheckBox *frame_, *shadows_, *manual_;
    std::optional<RoomKit> kit_;
    fs::path kitPath_;
    std::string installedPrefix_;
    int cellSize_=16;
    bool painting_=false;
    bool editing_=false;
};
}
