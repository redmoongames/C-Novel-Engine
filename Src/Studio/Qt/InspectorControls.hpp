#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QPushButton>

namespace cn::studio::qt {

void styleInspector(QWidget& widget);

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
