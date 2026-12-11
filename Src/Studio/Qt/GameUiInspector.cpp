#include "Studio/Qt/GameView.hpp"

#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace cn::studio::qt {
namespace {

QString string(std::string_view text) {
    return QString::fromUtf8(text.data(),static_cast<qsizetype>(text.size()));
}

}

std::uint64_t GameView::requestUiInspection(std::optional<QPointF> point) {
    if (session_.empty()) throw std::runtime_error("Start Play Preview to inspect the UI");
    const auto id=uiInspectionId_+1;
    auto request=Json{{"id",id}};
    if (point) request["point"]={point->x(),point->y()};
    writeJson(session_/"ui-inspect-request.json",request);
    uiInspectionId_=id;
    return id;
}

Json GameView::uiInspection(std::uint64_t id) {
    if (session_.empty()) return {{"ok",false},{"code","player.offline"},{"error","Start Play Preview to inspect the UI"}};
    const auto file=session_/"ui-inspect.json";
    auto result=Json{{"ok",true},{"ready",false},{"captureId",id}};
    if (!fs::is_regular_file(file)) return result;
    auto inspection=readJson(file);
    const auto available=inspection.at("id").get<std::uint64_t>();
    if (available>id) return {{"ok",false},{"code","capture.superseded"},{"error","A newer capture is available"}};
    if (available<id) return result;
    const auto stem="ui-inspect-"+std::to_string(id);
    const auto bitmap=session_/(stem+".bmp");
    const auto png=session_/(stem+".png");
    if (!fs::is_regular_file(png)) {
        const QImage frame(QString::fromStdU16String(bitmap.u16string()));
        if (frame.isNull()) return result;
        if (!frame.save(QString::fromStdU16String(png.u16string()))) throw std::runtime_error("Cannot write inspected UI frame");
        if (id>1) {
            std::error_code cleanup;
            fs::remove(session_/("ui-inspect-"+std::to_string(id-1)+".png"),cleanup);
        }
    }
    result.update({{"ready",true},{"path",png.string()},{"ui",std::move(inspection)}});
    return result;
}

void GameView::openUiInspector() {
    if (!uiInspector_) {
        uiInspector_=new QDialog(this,Qt::Tool);
        uiInspector_->setObjectName("studioRuntimeUiInspector");
        uiInspector_->setWindowTitle(tr("Инспектор игрового UI"));
        uiInspector_->resize(680,460);
        auto* layout=new QVBoxLayout(uiInspector_);
        auto* toolbar=new QHBoxLayout;
        layout->addLayout(toolbar);
        auto* refresh=new QPushButton(tr("Обновить"),uiInspector_);
        auto* pick=new QPushButton(tr("Выбрать на кадре"),uiInspector_);
        toolbar->addWidget(refresh);
        toolbar->addWidget(pick);
        toolbar->addStretch();
        uiInspectionSummary_=new QLabel(uiInspector_);
        uiInspectionSummary_->setWordWrap(true);
        uiInspectionSummary_->setTextFormat(Qt::PlainText);
        layout->addWidget(uiInspectionSummary_);
        auto* split=new QSplitter(uiInspector_);
        uiInspectionTree_=new QTreeWidget(split);
        uiInspectionTree_->setHeaderLabels({tr("Canvas / Элемент"),tr("Состояние")});
        uiInspectionDetails_=new QPlainTextEdit(split);
        uiInspectionDetails_->setReadOnly(true);
        split->addWidget(uiInspectionTree_);
        split->addWidget(uiInspectionDetails_);
        layout->addWidget(split,1);
        connect(refresh,&QPushButton::clicked,this,[this]{
            if (!session_.empty()) requestUiInspection();
        });
        connect(pick,&QPushButton::clicked,this,[this]{
            if (session_.empty()) return;
            pickUi_=true;
            setCursor(Qt::CrossCursor);
            window()->activateWindow();
            setFocus(Qt::OtherFocusReason);
        });
        connect(uiInspector_,&QDialog::finished,this,[this]{ pickUi_=false; unsetCursor(); update(); });
        connect(uiInspectionTree_,&QTreeWidget::currentItemChanged,this,[this](QTreeWidgetItem* item){
            uiInspectionDetails_->setPlainText(item?item->data(0,Qt::UserRole).toString():QString{});
            uiInspectionHighlight_=item?item->data(0,Qt::UserRole+1).toRectF():QRectF{};
            update();
        });
    }
    uiInspector_->show();
    uiInspector_->raise();
    if (!session_.empty()) requestUiInspection();
    updateUiInspector();
}

void GameView::updateUiInspector() {
    if (session_.empty()) {
        uiInspectionSummary_->setText(tr("Нажмите Play для проверки живого Canvas."));
        uiInspectionTree_->clear();
        return;
    }
    if (uiInspectionId_==uiInspectionShown_) return;
    try {
        const auto result=uiInspection(uiInspectionId_);
        if (!result.value("ready",false)) return;
        const auto& ui=result.at("ui");
        uiInspectionShown_=uiInspectionId_;
        uiInspectionTree_->clear();
        const auto size=ui.value("size",std::array{0,0});
        uiInspectionSceneSize_={qreal(size[0]),qreal(size[1])};
        const auto action=string(ui.value("lastAction",std::string{}));
        const auto input=ui.value("lastInput",Json{});
        const auto target=input.is_object()?string(input.value("target",std::string{})):QString{};
        auto summary=tr("%1 × %2 · %3 · кадр %4\nВвод: %5\nДействие: %6")
            .arg(size[0]).arg(size[1]).arg(string(ui.value("locale",std::string{})))
            .arg(ui.at("frame").get<std::uint64_t>()).arg(target,action);
        if (const auto reload=ui.find("styleReload");reload!=ui.end() && !reload->value("ok",true)) {
            const auto issues=reload->value("issues",std::vector<std::string>{});
            if (!issues.empty()) summary+='\n'+tr("Используется предыдущий стиль. %1").arg(string(issues.front()));
        }
        uiInspectionSummary_->setText(summary);
        QTreeWidgetItem* selected=nullptr;
        const auto add=[&](auto& self,QTreeWidgetItem* parent,const Json& element)->void {
            auto* item=new QTreeWidgetItem(parent);
            auto label=string(element.at("tag").get<std::string>());
            if (const auto id=string(element.at("id").get<std::string>());!id.isEmpty()) label+="#"+id;
            item->setText(0,label);
            if (!element.at("visible").get<bool>()) item->setText(1,tr("Скрыт"));
            else if (element.at("focused").get<bool>()) item->setText(1,tr("В фокусе"));
            if (element.at("picked").get<bool>() || (!selected && element.at("focused").get<bool>())) selected=item;
            const auto bounds=element.at("bounds").get<std::array<qreal,4>>();
            item->setData(0,Qt::UserRole+1,QRectF(bounds[0],bounds[1],bounds[2],bounds[3]));
            auto details=element;
            details.erase("children");
            item->setData(0,Qt::UserRole,string(details.dump(2)));
            for (const auto& child:element.at("children")) self(self,item,child);
        };
        for (const auto& document:ui.at("documents")) {
            auto* root=new QTreeWidgetItem(uiInspectionTree_);
            root->setText(0,string(document.at("id").get<std::string>()));
            if (document.at("activeModal").get<bool>()) root->setText(1,tr("Принимает ввод"));
            add(add,root,document.at("tree"));
            root->setExpanded(true);
        }
        if (selected) {
            for (auto* parent=selected->parent();parent;parent=parent->parent()) parent->setExpanded(true);
            uiInspectionTree_->setCurrentItem(selected);
            uiInspectionTree_->scrollToItem(selected);
        }
    } catch (const std::exception& error) {
        uiInspectionSummary_->setText(string(error.what()));
    }
}

}
