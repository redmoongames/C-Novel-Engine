#include "Studio/Qt/InspectorControls.hpp"

#include <QDataStream>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QHBoxLayout>
#include <QIODevice>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QPainter>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>

namespace cn::studio::qt {
namespace {
const QColor accent("#7199D5");
const QColor border("#565656");
const QColor foreground("#DEDEDE");

QIcon toolIcon(const std::function<void(QPainter&)>& draw) {
    QPixmap image(32,32);
    image.setDevicePixelRatio(2);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(foreground,1.35,Qt::SolidLine,Qt::RoundCap));
    painter.setBrush(Qt::NoBrush);
    draw(painter);
    return QIcon(image);
}

class ObjectReferenceField final : public QWidget {
public:
    ObjectReferenceField(const QString& name,const QString& label,QString scene,QString current,
                         std::vector<ObjectReferenceChoice> choices,std::function<void(const QString&)> change,QWidget* parent,
                         QString invalidDropHint)
        : QWidget(parent),scene_(std::move(scene)),current_(std::move(current)),invalidDropHint_(std::move(invalidDropHint)),
          choices_(std::move(choices)),change_(std::move(change)) {
        setAcceptDrops(true);
        auto* layout=new QHBoxLayout(this);
        layout->setContentsMargins(0,0,0,0);
        layout->setSpacing(4);
        auto* field=new QLineEdit(this);
        field->setObjectName(name);
        field->setAccessibleName(label);
        field->setReadOnly(true);
        field->setAcceptDrops(false);
        field->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        field->setPlaceholderText(tr("Не выбран"));
        if (const auto* selected=choice(current_)) field->setText(selected->name);
        else if (!current_.isEmpty()) field->setText(current_);
        field->setToolTip(field->text().isEmpty()?tr("Перетащите объект из Иерархии"):field->text());
        layout->addWidget(field,1);
        auto* pick=new QToolButton(this);
        pick->setObjectName(name+QStringLiteral(".pick"));
        pick->setToolTip(tr("Выбрать объект"));
        pick->setAccessibleName(pick->toolTip());
        pick->setEnabled(!choices_.empty() || !current_.isEmpty());
        pick->setFixedWidth(27);
        pick->setIcon(toolIcon([](QPainter& painter){
            painter.drawEllipse(QPointF(8,8),5,5);
            painter.setBrush(foreground);
            painter.drawEllipse(QPointF(8,8),1.25,1.25);
        }));
        layout->addWidget(pick);
        connect(pick,&QToolButton::clicked,this,[this]{pickObject();});
    }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override { acceptReference(*event); }
    void dragMoveEvent(QDragMoveEvent* event) override { acceptReference(*event); }
    void dropEvent(QDropEvent* event) override {
        const auto id=dropId(*event);
        if (id.isEmpty() || !choice(id)) {
            if (!id.isEmpty() && !invalidDropHint_.isEmpty())
                QToolTip::showText(mapToGlobal(event->position().toPoint()),invalidDropHint_,this);
            event->ignore();
            return;
        }
        event->setDropAction(Qt::CopyAction);
        event->accept();
        if (id!=current_) change_(id);
    }

private:
    const ObjectReferenceChoice* choice(const QString& id) const {
        const auto found=std::ranges::find(choices_,id,&ObjectReferenceChoice::id);
        return found==choices_.end()?nullptr:&*found;
    }

    QString dropId(const QDropEvent& event) const {
        if (!event.possibleActions().testFlag(Qt::CopyAction) || !event.mimeData()->hasFormat(sceneObjectMime)) return {};
        auto bytes=event.mimeData()->data(sceneObjectMime);
        QDataStream stream(bytes);
        QString scene,id;
        stream >> scene >> id;
        return stream.status()==QDataStream::Ok && scene==scene_?id:QString{};
    }

    void acceptReference(QDropEvent& event) const {
        const auto id=dropId(event);
        if (id.isEmpty() || (!choice(id) && invalidDropHint_.isEmpty())) { event.ignore(); return; }
        event.setDropAction(Qt::CopyAction);
        event.accept();
    }

    void pickObject() {
        QDialog dialog(window());
        dialog.setObjectName("objectReferenceDialog");
        dialog.setWindowTitle(tr("Выбрать объект"));
        dialog.resize(400,370);
        styleInspector(dialog);
        auto* layout=new QVBoxLayout(&dialog);
        auto* search=new QLineEdit(&dialog);
        search->setObjectName("objectReferenceSearch");
        search->setPlaceholderText(tr("Поиск по объектам"));
        search->setClearButtonEnabled(true);
        auto* list=new QListWidget(&dialog);
        list->setObjectName("objectReferenceResults");
        auto* buttons=new QDialogButtonBox(&dialog);
        auto* add=buttons->addButton(tr("Добавить"),QDialogButtonBox::AcceptRole);
        add->setObjectName("objectReferenceAdd");
        buttons->addButton(tr("Отмена"),QDialogButtonBox::RejectRole);
        layout->addWidget(search);
        layout->addWidget(list,1);
        layout->addWidget(buttons);
        const auto fill=[&]{
            const auto prior=list->currentItem()?list->currentItem()->data(Qt::UserRole).toString():current_;
            const auto filter=search->text().trimmed();
            list->clear();
            for (const auto& candidate:choices_) {
                if (!candidate.name.contains(filter,Qt::CaseInsensitive) && !candidate.id.contains(filter,Qt::CaseInsensitive)) continue;
                auto* item=new QListWidgetItem(candidate.name,list);
                item->setData(Qt::UserRole,candidate.id);
                if (candidate.id==prior) list->setCurrentItem(item);
            }
            if (!list->currentItem() && list->count()==1) list->setCurrentRow(0);
            add->setEnabled(list->currentItem()!=nullptr);
        };
        QString selected;
        connect(search,&QLineEdit::textChanged,&dialog,fill);
        connect(list,&QListWidget::currentItemChanged,&dialog,[add](QListWidgetItem* item){add->setEnabled(item!=nullptr);});
        const auto choose=[&]{
            if (const auto* item=list->currentItem()) {
                selected=item->data(Qt::UserRole).toString();
                dialog.accept();
            }
        };
        connect(add,&QPushButton::clicked,&dialog,choose);
        connect(list,&QListWidget::itemDoubleClicked,&dialog,choose);
        connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        if (!current_.isEmpty())
            connect(buttons->addButton(tr("Очистить"),QDialogButtonBox::ResetRole),&QPushButton::clicked,&dialog,&QDialog::accept);
        fill();
        search->setFocus();
        if (dialog.exec()==QDialog::Accepted && selected!=current_) change_(selected);
    }

    QString scene_,current_,invalidDropHint_;
    std::vector<ObjectReferenceChoice> choices_;
    std::function<void(const QString&)> change_;
};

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

void setSceneObjectDrag(QMimeData& data,const QString& scene,const QString& id) {
    QByteArray bytes;
    QDataStream stream(&bytes,QIODevice::WriteOnly);
    stream << scene << id;
    data.setData(sceneObjectMime,bytes);
}

QWidget* objectReferenceField(const QString& name,const QString& label,const QString& scene,const QString& current,
    std::vector<ObjectReferenceChoice> choices,std::function<void(const QString&)> change,QWidget* parent,const QString& invalidDropHint) {
    return new ObjectReferenceField(name,label,scene,current,std::move(choices),std::move(change),parent,invalidDropHint);
}

QIcon inspectorLockIcon(bool locked) {
    return toolIcon([locked](QPainter& painter){
        if (locked) painter.setPen(QPen(accent,1.5,Qt::SolidLine,Qt::RoundCap));
        painter.drawRoundedRect(QRectF(3,7,10,7),1.25,1.25);
        painter.drawArc(QRectF(5,2,6,9),locked?0:30*16,locked?180*16:150*16);
        painter.drawLine(QPointF(5,6),QPointF(5,7));
        if (locked) painter.drawLine(QPointF(11,6),QPointF(11,7));
        painter.drawLine(QPointF(8,10),QPointF(8,11));
    });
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
