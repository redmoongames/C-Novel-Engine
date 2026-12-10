#include "Studio/Qt/FrameProfiler.hpp"
#include "Studio/Qt/StudioTranslator.hpp"
#include "Core/FrameProfile.hpp"
#include "Studio/Qt/GameView.hpp"

#include <QFileDialog>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace cn::studio::qt {
namespace {

constexpr double frameBudgetMs=1000./60.;

QString number(double value) { return QLocale().toString(value,'f',2); }

double timing(const Json& frame,const char* key) {
    const auto value=frame.find(key);
    return value!=frame.end() && value->is_number()?value->get<double>():0.;
}

}

class FrameGraph final : public QWidget {
public:
    explicit FrameGraph(QWidget* parent):QWidget(parent) {
        setObjectName("profilerFrameGraph");
        setAccessibleName(tr("График времени кадров"));
        setToolTip(tr("Пунктирная линия показывает бюджет кадра при 60 FPS."));
        setFocusPolicy(Qt::StrongFocus);
        setMinimumHeight(130);
    }

    void setTimes(std::vector<double> times) { times_=std::move(times); }
    void select(int index) {
        if (times_.empty()) return;
        selected_=std::clamp(index,0,int(times_.size())-1);
        if (onSelect) onSelect(selected_);
        update();
    }

    std::function<void(int)> onSelect;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(),palette().base());
        const auto area=plot();
        if (times_.empty() || area.width()<=0 || area.height()<=0) return;
        painter.setRenderHint(QPainter::Antialiasing);
        const auto limit=std::max(frameBudgetMs*1.35,*std::ranges::max_element(times_)*1.1);
        const auto y=[&](double value){ return area.bottom()-area.height()*value/limit; };
        const auto x=[&](int index){ return area.left()+area.width()*index/std::max(1,int(times_.size())-1); };
        painter.setPen(palette().mid().color());
        painter.drawLine(QPointF(area.left(),area.bottom()),QPointF(area.right(),area.bottom()));
        auto budgetColor=palette().text().color();
        budgetColor.setAlpha(100);
        painter.setPen(QPen(budgetColor,1,Qt::DashLine));
        painter.drawLine(QPointF(area.left(),y(frameBudgetMs)),QPointF(area.right(),y(frameBudgetMs)));
        painter.setPen(palette().text().color());
        if (area.bottom()-y(frameBudgetMs)>22)
            painter.drawText(QRectF(2,y(frameBudgetMs)-9,area.left()-7,18),Qt::AlignRight|Qt::AlignVCenter,
                             QLocale().toString(frameBudgetMs,'f',1));
        painter.drawText(QRectF(2,area.top()-8,area.left()-7,18),Qt::AlignRight|Qt::AlignVCenter,
                         QLocale().toString(limit,'f',0));
        painter.drawText(QRectF(2,area.bottom()-14,area.left()-7,16),Qt::AlignRight|Qt::AlignVCenter,tr("0 мс"));
        QPolygonF points;
        points.reserve(qsizetype(times_.size()));
        for (int i=0;i<int(times_.size());++i) points.append({x(i),y(times_[i])});
        painter.setPen(QPen(palette().highlight().color(),1.7));
        painter.drawPolyline(points);
        painter.drawLine(QPointF(x(selected_),area.top()),QPointF(x(selected_),area.bottom()));
        painter.setBrush(palette().highlight());
        painter.drawEllipse(points.at(selected_),4,4);
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button()==Qt::LeftButton) selectAt(event->position().x());
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (event->buttons().testFlag(Qt::LeftButton)) selectAt(event->position().x());
    }
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key()==Qt::Key_Left) select(selected_-1);
        else if (event->key()==Qt::Key_Right) select(selected_+1);
        else if (event->key()==Qt::Key_Home) select(0);
        else if (event->key()==Qt::Key_End) select(int(times_.size())-1);
        else QWidget::keyPressEvent(event);
    }

private:
    QRectF plot() const { return QRectF(rect()).adjusted(49,12,-12,-12); }
    void selectAt(double x) {
        const auto area=plot();
        if (area.width()>0)
            select(int(std::lround((x-area.left())/area.width()*std::max(0,int(times_.size())-1))));
    }
    std::vector<double> times_;
    int selected_=0;
};

FrameProfiler::FrameProfiler(GameView& view,QWidget* parent):QDialog(parent),view_(view) {
    setObjectName("frameProfiler");
    setWindowTitle(tr("Профайлер кадров"));
    resize(650,660);
    auto* layout=new QVBoxLayout(this);
    auto* controls=new QHBoxLayout;
    record_=new QPushButton(tr("Записать %1 с").arg(frameCaptureSeconds),this);
    record_->setObjectName("recordFrameProfile");
    peak_=new QPushButton(tr("К пику"),this);
    peak_->setObjectName("selectProfilePeak");
    auto* open=new QPushButton(tr("Открыть запись…"),this);
    open->setObjectName("openFrameProfile");
    save_=new QPushButton(tr("Сохранить…"),this);
    save_->setObjectName("saveFrameProfile");
    for (auto* button:{record_,peak_,open,save_}) controls->addWidget(button);
    controls->addStretch();
    layout->addLayout(controls);
    status_=new QLabel(tr("Запустите сцену в Game View, чтобы записать кадры."),this);
    status_->setObjectName("frameProfileStatus");
    summary_=new QLabel(this);
    summary_->setObjectName("frameProfileSummary");
    details_=new QLabel(this);
    details_->setObjectName("frameProfileDetails");
    for (auto* label:{status_,summary_,details_}) {
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
    }
    layout->addWidget(status_);
    layout->addWidget(summary_);
    graph_=new FrameGraph(this);
    layout->addWidget(graph_,1);
    layout->addWidget(details_);
    timings_=new QTableWidget(0,2,this);
    timings_->setObjectName("frameProfileTimings");
    timings_->setHorizontalHeaderLabels({tr("Этап кадра"),tr("мс")});
    timings_->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
    timings_->horizontalHeader()->setSectionResizeMode(1,QHeaderView::ResizeToContents);
    timings_->verticalHeader()->hide();
    timings_->verticalHeader()->setDefaultSectionSize(22);
    timings_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    timings_->setSelectionMode(QAbstractItemView::NoSelection);
    layout->addWidget(timings_,2);
    graph_->onSelect=[this](int index){ showFrame(index); };
    record_->setEnabled(false);
    peak_->setEnabled(false);
    save_->setEnabled(false);
    connect(record_,&QPushButton::clicked,this,[this]{ record(); });
    connect(peak_,&QPushButton::clicked,this,[this]{ graph_->select(peakIndex_); });
    connect(open,&QPushButton::clicked,this,[this]{ openCapture(); });
    connect(save_,&QPushButton::clicked,this,[this]{ saveCapture(); });
    pollTimer_.setInterval(75);
    connect(&pollTimer_,&QTimer::timeout,this,[this]{ poll(); });
}

void FrameProfiler::setSession(fs::path session) {
    session_=std::move(session);
    record_->setEnabled(true);
    status_->clear();
}

void FrameProfiler::finishSession() {
    session_.clear();
    if (!result_.empty()) {
        poll();
        if (!result_.empty()) {
            complete();
            status_->setText(tr("Player завершился до получения записи."));
        }
    }
    record_->setEnabled(false);
}

void FrameProfiler::record() {
    if (session_.empty() || !result_.empty()) return;
    const auto request=std::to_string(++request_);
    try {
        view_.beginProfile();
        writeText(session_/"profile-request",request);
        result_=session_/("profile-"+request+".json");
        recording_.start();
        pollTimer_.start();
        record_->setEnabled(false);
        status_->setText(tr("Записываются кадры Game View…"));
    } catch (const std::exception& error) {
        complete();
        status_->setText(studioDiagnostic(error.what()));
    }
}

void FrameProfiler::complete() {
    pollTimer_.stop();
    result_.clear();
    view_.finishProfile();
    record_->setEnabled(!session_.empty());
}

void FrameProfiler::poll() {
    std::error_code error;
    if (!fs::is_regular_file(result_,error)) {
        if (recording_.elapsed()>12000) {
            if (!session_.empty()) fs::remove(session_/"profile-request",error);
            complete();
            status_->setText(tr("Player не вернул запись вовремя."));
        }
        return;
    }
    try {
        auto capture=readJson(result_);
        view_.finishProfile(&capture);
        showCapture(std::move(capture));
    } catch (const std::exception& failure) {
        status_->setText(studioDiagnostic(failure.what()));
    }
    fs::remove(result_,error);
    complete();
}

void FrameProfiler::showCapture(Json capture) {
    const auto& frames=capture.at("frames");
    const auto source=capture.at("source").get<std::string>();
    if (capture.at("schema")!=1 || !frames.is_array() || frames.empty() || frames.size()>4096 ||
        (source!="game-view" && source!="player"))
        throw std::runtime_error(tr("Некорректная запись кадров.").toStdString());
    std::vector<double> times;
    times.reserve(frames.size());
    for (const auto& frame:frames) {
        const auto value=frame.at("totalMs").get<double>();
        if (!std::isfinite(value) || value<0. || !frame.at("frame").is_number_unsigned())
            throw std::runtime_error(tr("Некорректное время или номер кадра.").toStdString());
        times.push_back(value);
    }
    const auto peak=std::ranges::max_element(times);
    peakIndex_=int(peak-times.begin());
    auto ordered=times;
    std::ranges::sort(ordered);
    const auto over=std::ranges::count_if(times,[](double time){ return time>frameBudgetMs; });
    const auto description=tr("%1 · %2 · %3 × %4 · %5")
        .arg(source=="game-view"?tr("Game View"):tr("Отдельный Player"))
        .arg(QString::fromStdString(capture.at("scene").get<std::string>()))
        .arg(capture.at("width").get<int>()).arg(capture.at("height").get<int>())
        .arg(QString::fromStdString(capture.at("renderer").get<std::string>()));
    summary_->setText(description+'\n'+tr("Кадров %1 · p95 %2 мс · пик %3 мс · выше бюджета %4")
        .arg(times.size()).arg(number(ordered.at((95*ordered.size()-1)/100)),number(*peak)).arg(over));
    capture_=std::move(capture);
    status_->clear();
    peak_->setEnabled(true);
    save_->setEnabled(true);
    graph_->setTimes(std::move(times));
    graph_->select(peakIndex_);
}

void FrameProfiler::showFrame(int index) {
    const auto& frame=capture_.at("frames").at(index);
    const auto id=frame.at("frame").get<quint64>();
    graph_->setProperty("selectedFrame",QVariant::fromValue(id));
    const auto bytes=timing(frame,"previewBytes");
    details_->setText(tr("Кадр %1 · %2 мс · источников %3 · препятствий %4")
        .arg(id).arg(number(timing(frame,"totalMs"))).arg(qlonglong(timing(frame,"lights")))
        .arg(qlonglong(timing(frame,"occluders")))+
        (bytes>0?tr(" · BMP %1 КиБ").arg(number(bytes/1024.)):QString{}));
    const auto field=[&](const char* key) -> std::optional<double> {
        if (!frame.contains(key) || !frame.at(key).is_number()) return {};
        return timing(frame,key);
    };
    const auto transfer=timing(frame,"readbackMs")+timing(frame,"encodeMs")+timing(frame,"writeMs");
    const std::pair<QString,std::optional<double>> lines[]{
        {tr("Обновление игры"),field("updateMs")},
        {tr("Мир со светом"),field("worldMs")},
        {tr("    Освещение"),field("lightingMs")},
        {tr("        Подготовка света"),field("lightSetupMs")},
        {tr("        Источники и тени"),field("lightDrawMs")},
        {tr("        Композиция света"),field("lightCompositeMs")},
        {tr("Интерфейс SDL"),field("legacyUiMs")},
        {tr("Интерфейс RmlUi"),field("rmlUiMs")},
        {tr("    Обновление и раскладка RmlUi"),field("rmlLayoutMs")},
        {tr("    Рисование RmlUi"),field("rmlRenderMs")},
        {tr("Передача кадра из Player"),bytes>0?std::optional<double>(transfer):std::nullopt},
        {tr("    Считывание кадра"),bytes>0?field("readbackMs"):std::nullopt},
        {tr("    Кодирование BMP"),bytes>0?field("encodeMs"):std::nullopt},
        {tr("    Запись в канал"),bytes>0?field("writeMs"):std::nullopt},
        {tr("Декодирование в Studio"),field("decodeMs")},
        {tr("Рисование кадра в Studio"),field("paintMs")},
        {tr("Вызов Present"),field("presentMs")},
        {tr("Задержка цикла"),field("delayMs")}
    };
    timings_->setRowCount(int(std::size(lines)));
    int row=0;
    for (const auto& [label,value]:lines) {
        timings_->setItem(row,0,new QTableWidgetItem(label));
        auto* item=new QTableWidgetItem(value?number(*value):QStringLiteral("—"));
        item->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);
        timings_->setItem(row++,1,item);
    }
}

void FrameProfiler::openCapture() {
    const auto path=QFileDialog::getOpenFileName(this,tr("Открыть запись кадров"),{},tr("Записи кадров (*.json)"));
    if (path.isEmpty()) return;
    try { showCapture(readJson(fs::path(path.toStdU16String()))); }
    catch (const std::exception& error) { status_->setText(studioDiagnostic(error.what())); }
}

void FrameProfiler::saveCapture() {
    const auto path=QFileDialog::getSaveFileName(this,tr("Сохранить запись кадров"),"frame-profile.json",
                                                tr("Записи кадров (*.json)"));
    if (path.isEmpty()) return;
    try { writeJson(fs::path(path.toStdU16String()),capture_); }
    catch (const std::exception& error) { status_->setText(studioDiagnostic(error.what())); }
}

}
