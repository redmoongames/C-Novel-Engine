#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QPushButton>
#include <functional>
#include <vector>

class QMimeData;

namespace cn::studio::qt {

void styleInspector(QWidget& widget);
inline constexpr auto sceneObjectMime="application/x-cnovel-scene-object";
struct ObjectReferenceChoice { QString id, name; };
void setSceneObjectDrag(QMimeData& data,const QString& scene,const QString& id);
QWidget* objectReferenceField(const QString& name,const QString& label,const QString& scene,const QString& current,
    std::vector<ObjectReferenceChoice> choices,std::function<void(const QString&)> change,QWidget* parent,
    const QString& invalidDropHint={});
QIcon inspectorLockIcon(bool locked);

class InspectorCheckBox final : public QCheckBox {
public:
    using QCheckBox::QCheckBox;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent* event) override;
    bool hitButton(const QPoint& pos) const override { return rect().contains(pos); }
};

class InspectorChoice final : public QComboBox {
public:
    using QComboBox::QComboBox;

protected:
    void paintEvent(QPaintEvent* event) override;
};

class InspectorDisclosure final : public QPushButton {
public:
    InspectorDisclosure(const QString& title, const QString& section, QWidget* parent);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QString section_;
};

}
