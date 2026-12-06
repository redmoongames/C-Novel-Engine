#include "Studio/Qt/InspectorControls.hpp"

#include <QPainter>

#include <algorithm>

namespace cn::studio::qt {
namespace {
const QColor accent("#7199D5");
const QColor border("#565656");
const QColor foreground("#DEDEDE");

void chevron(QPainter& painter, const QPointF& center, bool down, const QColor& color) {
    painter.setPen(QPen(color,1.4,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    if (down) painter.drawPolyline(QPolygonF{center+QPointF(-3,-1.5),center+QPointF(0,1.5),center+QPointF(3,-1.5)});
    else painter.drawPolyline(QPolygonF{center+QPointF(-1.5,-3),center+QPointF(1.5,0),center+QPointF(-1.5,3)});
}

void sectionIcon(QPainter& painter, const QString& section) {
    painter.setPen(QPen(accent,1.25,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    if (section=="transform") {
        painter.drawPolyline(QPolygonF{{1,1},{1,10},{10,10}});
        painter.drawPolyline(QPolygonF{{3,1},{1,1},{1,3}});
        painter.drawPolyline(QPolygonF{{8,8},{10,10},{8,12}});
    } else if (section=="sprite") {
        painter.drawRoundedRect(QRectF(1,1,10,10),2,2);
        painter.drawPolyline(QPolygonF{{2,9},{5,6},{7,8},{9,6},{11,8}});
    } else if (section=="audioSource") {
        painter.drawPolygon(QPolygonF{{1,4},{3,4},{6,2},{6,10},{3,8},{1,8}});
        painter.drawArc(QRectF(3.5,2,8,8),-50*16,100*16);
    } else if (section=="lightSource") {
        painter.drawEllipse(QRectF(3.5,3.5,5,5));
        painter.drawLines(QVector<QLineF>{{0,6,2,6},{10,6,12,6},{6,0,6,2},{6,10,6,12}});
    } else if (section=="on_interaction" || section=="on_enter") {
        painter.drawPolyline(QPolygonF{{7,0},{2,7},{6,7},{5,12},{10,5},{6,5},{7,0}});
    } else {
        const QColor muted("#ABABAB");
        painter.setPen(QPen(muted,1.2,section=="collider"?Qt::DashLine:Qt::SolidLine));
        painter.drawRoundedRect(QRectF(1.5,1.5,9,9),2,2);
    }
}
}

void styleInspector(QWidget& widget) {
    widget.setStyleSheet(QStringLiteral(R"QSS(
        QWidget { color: #DEDEDE; }
        QDialog, QScrollArea#studioInspector, QWidget#inspectorBody {
            background: #303030;
        }
        QFrame#inspectorSummary {
            background: #393939; border: 1px solid #4B4B4B; border-radius: 6px;
        }
        QLabel#inspectorTitle { color: #DEDEDE; font-weight: 700; }
        QLabel[inspectorLabel="true"] { color: #C3C3C3; }
        QLabel[inspectorAxis="x"] { color: #E3A39F; font-weight: 600; }
        QLabel[inspectorAxis="y"] { color: #A6C998; font-weight: 600; }
        QFrame#inspectorCard {
            background: #383838; border: 1px solid #484848; border-radius: 6px;
        }
        QWidget#inspectorSectionHeader {
            background: #414141; border-radius: 4px;
        }
        QLineEdit, QDoubleSpinBox, QSpinBox, QComboBox {
            background: #333333; color: #DEDEDE; border: 1px solid #515151;
            border-radius: 4px; min-height: 17px; padding: 1px 5px;
            selection-background-color: #3E5F96; selection-color: #F3F4F7;
        }
        QLineEdit:focus, QDoubleSpinBox:focus, QSpinBox:focus, QComboBox:focus {
            border-color: #7199D5;
        }
        QDoubleSpinBox QLineEdit, QSpinBox QLineEdit {
            background: transparent; border: none; padding: 0; min-height: 0;
        }
        QComboBox { padding-right: 21px; }
        QComboBox::drop-down { border: none; width: 20px; background: transparent; }
        QComboBox::down-arrow { width: 0px; height: 0px; }
        QAbstractItemView {
            color: #DEDEDE; background: #383838; border: 1px solid #505050;
            selection-background-color: #3E5F96; selection-color: #F3F4F7; outline: 0;
        }
        QHeaderView::section { color: #DEDEDE; background: #414141; padding: 4px; border: none; }
        QPushButton, QToolButton {
            color: #DEDEDE; background: #424242; border: 1px solid #565656;
            padding: 3px 8px; min-height: 17px; border-radius: 4px;
        }
        QPushButton:hover, QToolButton:hover { background: #505050; border-color: #626262; }
        QPushButton:pressed, QToolButton:pressed { background: #313131; }
        QPushButton:focus, QToolButton:focus { border-color: #7199D5; }
        QPushButton:disabled, QToolButton:disabled { color: #969696; background: #373737; }
        QPushButton[inspectorRole="section"] {
            text-align: left; padding: 3px 4px 3px 34px; min-height: 19px;
            background: transparent; border-color: transparent; font-weight: 600;
        }
        QPushButton[inspectorRole="section"]:hover { background: #4B4B4B; }
        QPushButton[inspectorRole="section"]:focus { border-color: #7199D5; }
        QPushButton[inspectorRole="sectionMenu"] {
            padding: 0px; background: transparent; border-color: transparent;
            color: #C3C3C3; font-weight: 700;
        }
        QPushButton[inspectorRole="sectionMenu"]:hover { background: #505050; }
        QPushButton[inspectorRole="sectionMenu"]:focus { border-color: #7199D5; }
        QPushButton#inspectorAddComponent {
            background: #3B4658; color: #E0EAFB; border-color: #586C8C; font-weight: 600; min-height: 23px;
        }
        QPushButton#inspectorAddComponent:hover { background: #485D7A; }
        QPushButton#inspectorAddComponent:focus { border-color: #7199D5; }
        QMenu {
            background: #3A3A3A; border: 1px solid #565656; padding: 4px;
            color: #DEDEDE;
        }
        QMenu::item { padding: 5px 18px 5px 8px; border-radius: 3px; }
        QMenu::item:selected { background: #3E5F96; }
        QMenu::item:disabled { color: #969696; }
        QScrollBar { background: #303030; margin: 0; }
        QScrollBar:vertical { width: 10px; }
        QScrollBar:horizontal { height: 10px; }
        QScrollBar::handle { background: #555555; min-width: 24px; min-height: 24px; border-radius: 4px; }
        QScrollBar::handle:hover { background: #6A6A6A; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
    )QSS"));
}

QSize InspectorCheckBox::sizeHint() const {
    return {text().isEmpty()?22:27+fontMetrics().horizontalAdvance(text()),
            std::max(20,fontMetrics().height()+3)};
}

void InspectorCheckBox::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool active=checkState()!=Qt::Unchecked;
    const QRectF box(4,(height()-14)/2.,14,14);
    painter.setPen(QPen(hasFocus() || active?accent:border,1.2));
    painter.setBrush(active?QColor("#3B5175"):QColor(isDown()?"#3D3D3D":"#2C2C2C"));
    painter.drawRoundedRect(box,3,3);
    painter.setPen(QPen(accent,1.65,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    if (checkState()==Qt::Checked)
        painter.drawPolyline(QPolygonF{box.topLeft()+QPointF(3.5,7.5),box.topLeft()+QPointF(6,10),box.topLeft()+QPointF(10.5,4.5)});
    if (checkState()==Qt::PartiallyChecked)
        painter.drawLine(box.topLeft()+QPointF(4,7),box.topLeft()+QPointF(10,7));
    painter.setPen(isEnabled()?foreground:QColor("#969696"));
    painter.drawText(rect().adjusted(25,0,0,0),Qt::AlignVCenter|Qt::AlignLeft|Qt::TextShowMnemonic,text());
}

void InspectorChoice::paintEvent(QPaintEvent* event) {
    QComboBox::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    chevron(painter,{width()-11.,height()/2.},true,hasFocus()?accent:QColor("#BCBCBC"));
}

InspectorDisclosure::InspectorDisclosure(const QString& title,const QString& section,QWidget* parent)
    : QPushButton(title,parent),section_(section) {
    setProperty("inspectorRole","section");
    setCheckable(true);
    setFocusPolicy(Qt::StrongFocus);
}

void InspectorDisclosure::paintEvent(QPaintEvent* event) {
    QPushButton::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    chevron(painter,{9.,height()/2.},isChecked(),QColor("#BCBCBC"));
    painter.translate(17.,(height()-12)/2.);
    sectionIcon(painter,section_);
}

}
