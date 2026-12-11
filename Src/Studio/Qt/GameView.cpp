#include "Studio/Qt/GameView.hpp"
#include "Core/FrameProfile.hpp"

#include <SDL3/SDL.h>

#include <QFocusEvent>
#include <QDialog>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QtEndian>

#include <algorithm>

namespace cn::studio::qt {
namespace {

int scancode(int key) {
    if (key>=Qt::Key_A && key<=Qt::Key_Z) return SDL_SCANCODE_A+key-Qt::Key_A;
    if (key>=Qt::Key_1 && key<=Qt::Key_9) return SDL_SCANCODE_1+key-Qt::Key_1;
    if (key>=Qt::Key_F1 && key<=Qt::Key_F12) return SDL_SCANCODE_F1+key-Qt::Key_F1;
    switch (key) {
        case Qt::Key_0: return SDL_SCANCODE_0;
        case Qt::Key_Escape: return SDL_SCANCODE_ESCAPE;
        case Qt::Key_Space: return SDL_SCANCODE_SPACE;
        case Qt::Key_Tab: case Qt::Key_Backtab: return SDL_SCANCODE_TAB;
        case Qt::Key_Return: case Qt::Key_Enter: return SDL_SCANCODE_RETURN;
        case Qt::Key_Up: return SDL_SCANCODE_UP;
        case Qt::Key_Down: return SDL_SCANCODE_DOWN;
        case Qt::Key_Left: return SDL_SCANCODE_LEFT;
        case Qt::Key_Right: return SDL_SCANCODE_RIGHT;
        case Qt::Key_Backspace: return SDL_SCANCODE_BACKSPACE;
        case Qt::Key_Delete: return SDL_SCANCODE_DELETE;
        case Qt::Key_Home: return SDL_SCANCODE_HOME;
        case Qt::Key_End: return SDL_SCANCODE_END;
        default: return SDL_SCANCODE_UNKNOWN;
    }
}

unsigned modifiers(Qt::KeyboardModifiers keys) {
    unsigned result=0;
    if (keys.testFlag(Qt::ShiftModifier)) result|=SDL_KMOD_SHIFT;
    if (keys.testFlag(Qt::AltModifier)) result|=SDL_KMOD_ALT;
    if (keys.testFlag(Qt::ControlModifier)) result|=SDL_KMOD_CTRL;
    if (keys.testFlag(Qt::MetaModifier)) result|=SDL_KMOD_GUI;
    return result;
}

}

GameView::GameView(QWidget* parent):QWidget(parent) {
    setObjectName("studioGameView");
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    timer_.setInterval(32);
    connect(&timer_,&QTimer::timeout,this,[this]{ poll(); });
}

void GameView::start(fs::path session) {
    finish();
    session_=std::move(session);
    timer_.start();
    if (uiInspector_) requestUiInspection();
    update();
}

void GameView::finish() {
    timer_.stop();
    session_.clear();
    image_={};
    partialFrame_.clear();
    imageFrame_=0;
    finishProfile();
    setProperty("hasFrame",false);
    input_.clear();
    motion_.reset();
    packet_=0;
    uiInspectionId_=0;
    uiInspectionShown_=0;
    pickUi_=false;
    unsetCursor();
    if (uiInspector_) updateUiInspector();
    update();
}

QRectF GameView::frameRect() const {
    if (image_.isNull() || size().isEmpty()) return {};
    const auto dpr=devicePixelRatioF();
    const QSize viewport{int(width()*dpr),int(height()*dpr)};
    const auto scale=std::min(viewport.width()/image_.width(),viewport.height()/image_.height());
    const auto drawn=scale>0?image_.size()*scale:image_.size().scaled(viewport,Qt::KeepAspectRatio);
    // Center on a physical pixel so Retina preview does not split source pixels.
    const auto x=(viewport.width()-drawn.width())/2;
    const auto y=(viewport.height()-drawn.height())/2;
    return QRectF(x/dpr,y/dpr,drawn.width()/dpr,drawn.height()/dpr);
}

void GameView::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(),QColor(21,21,23));
    if (!image_.isNull()) {
        auto entry=presentation_.find(imageFrame_);
        auto* time=entry!=presentation_.end() && !entry->paintMs?&entry->paintMs.emplace(0.):nullptr;
        ProfileTimer paint(time);
        painter.setRenderHint(QPainter::SmoothPixmapTransform,false);
        painter.drawImage(frameRect(),image_);
        if (uiInspector_ && uiInspector_->isVisible() && uiInspectionSceneSize_.width()>0 && !uiInspectionHighlight_.isEmpty()) {
            const auto box=frameRect();
            const auto sx=box.width()/uiInspectionSceneSize_.width(),sy=box.height()/uiInspectionSceneSize_.height();
            painter.setPen(QPen(QColor(102,228,251),2));
            painter.drawRect(QRectF(box.x()+uiInspectionHighlight_.x()*sx,box.y()+uiInspectionHighlight_.y()*sy,
                                    uiInspectionHighlight_.width()*sx,uiInspectionHighlight_.height()*sy));
        }
    }
    else {
        painter.setPen(palette().color(QPalette::WindowText));
        painter.drawText(rect(),Qt::AlignCenter,session_.empty()?tr("Нажмите Play для запуска сцены"):tr("Запуск игры…"));
    }
}

void GameView::poll() {
    if (motion_) { input_.push_back(std::move(*motion_)); motion_.reset(); }
    if (!input_.empty()) {
        try {
            writeJson(session_/("input-"+std::to_string(packet_)+".json"),input_);
            ++packet_;
            input_.clear();
        } catch (const std::exception&) {
            // The player can close while an input batch is being published.
        }
    }
    if (uiInspector_) updateUiInspector();
}

void GameView::receiveFrames(QByteArray bytes) {
    if (session_.empty() || bytes.isEmpty()) return;
    if (!partialFrame_.isEmpty()) {
        partialFrame_.append(bytes);
        bytes=std::move(partialFrame_);
    }
    qsizetype consumed=0,imageStart=0,imageSize=0;
    quint64 frame=0;
    for (;;) {
        const auto sync=bytes.indexOf("CNF",consumed);
        if (sync<0) {
            consumed=std::max(consumed,bytes.size()-2);
            break;
        }
        consumed=sync;
        if (bytes.size()-sync<8) break;
        const auto version=bytes[sync+3];
        const qsizetype header=version=='2'?16:8;
        const auto size=qFromBigEndian<quint32>(bytes.constData()+sync+4);
        if ((version!='1' && version!='2') || size==0 || size>64*1024*1024) {
            ++consumed;
            continue;
        }
        if (bytes.size()-sync<header+size) break;
        imageStart=sync+header;
        imageSize=size;
        frame=version=='2'?qFromBigEndian<quint64>(bytes.constData()+sync+8):0;
        consumed=imageStart+imageSize;
    }
    if (imageSize) {
        double decodeMs=0;
        ProfileTimer decode(profiling_ && frame?&decodeMs:nullptr);
        QImage nextImage=QImage::fromData(reinterpret_cast<const uchar*>(bytes.constData()+imageStart),imageSize,"BMP");
        decode.stop();
        if (!nextImage.isNull()) {
            image_=std::move(nextImage);
            imageFrame_=frame;
            if (profiling_ && frame) presentation_.insert(frame,Presentation{decodeMs,{}});
            setProperty("hasFrame",true);
            update();
        }
    }
    // The complete packets in a ready-read are consumed together. Retain only the unfinished tail.
    if (!consumed) partialFrame_=std::move(bytes);
    else partialFrame_=QByteArray(bytes.constData()+consumed,bytes.size()-consumed);
}

void GameView::beginProfile() {
    presentation_.clear();
    profiling_=true;
}

void GameView::finishProfile(Json* capture) {
    if (capture) for (auto& sample:capture->at("frames")) {
        const auto entry=presentation_.constFind(sample.at("frame").get<quint64>());
        if (entry==presentation_.cend()) continue;
        sample["decodeMs"]=entry->decodeMs;
        if (entry->paintMs) sample["paintMs"]=*entry->paintMs;
    }
    profiling_=false;
    presentation_.clear();
}

void GameView::send(Json event) {
    if (session_.empty()) return;
    // Flush the most recent pointer position before a button/key transition.
    if (motion_) { input_.push_back(std::move(*motion_)); motion_.reset(); }
    input_.push_back(std::move(event));
}

bool GameView::sendKey(QKeyEvent* event,bool down) {
    if (session_.empty()) return false;
    const auto code=scancode(event->key());
    if (code!=SDL_SCANCODE_UNKNOWN)
        send({{"kind",down?"down":"up"},{"key",code},{"mod",modifiers(event->modifiers())},{"repeat",event->isAutoRepeat()}});
    if (down && !event->text().isEmpty() && event->text().at(0).isPrint() &&
        !(modifiers(event->modifiers()) & (SDL_KMOD_CTRL | SDL_KMOD_GUI)))
        send({{"kind","text"},{"text",event->text().toStdString()}});
    return true;
}

bool GameView::focusNextPrevChild(bool next) {
    if (!session_.empty()) return false;
    return QWidget::focusNextPrevChild(next);
}

void GameView::keyPressEvent(QKeyEvent* event) {
    if (sendKey(event,true)) event->accept();
    else QWidget::keyPressEvent(event);
}

void GameView::keyReleaseEvent(QKeyEvent* event) {
    if (sendKey(event,false)) event->accept();
    else QWidget::keyReleaseEvent(event);
}

void GameView::sendButton(QMouseEvent* event,bool down) {
    if (session_.empty() || image_.isNull()) return;
    const auto box=frameRect();
    const auto point=event->position();
    if (box.isEmpty() || (down && !box.contains(point))) return;
    const auto button=event->button()==Qt::LeftButton?SDL_BUTTON_LEFT:
        event->button()==Qt::RightButton?SDL_BUTTON_RIGHT:SDL_BUTTON_MIDDLE;
    send({{"kind",down?"press":"release"},{"button",button},
          {"x",(point.x()-box.x())*image_.width()/box.width()},
          {"y",(point.y()-box.y())*image_.height()/box.height()}});
}

void GameView::mousePressEvent(QMouseEvent* event) {
    if (pickUi_) {
        const auto box=frameRect();
        const auto point=event->position();
        if (box.contains(point)) {
            pickUi_=false;
            unsetCursor();
            requestUiInspection(QPointF((point.x()-box.x())*image_.width()/box.width(),
                                       (point.y()-box.y())*image_.height()/box.height()));
        }
        return;
    }
    setFocus(Qt::MouseFocusReason);
    sendButton(event,true);
}

void GameView::mouseReleaseEvent(QMouseEvent* event) { sendButton(event,false); }

void GameView::mouseMoveEvent(QMouseEvent* event) {
    if (session_.empty() || image_.isNull()) return;
    const auto box=frameRect();
    if (box.isEmpty()) return;
    motion_=Json{{"kind","motion"},{"x",(event->position().x()-box.x())*image_.width()/box.width()},
                   {"y",(event->position().y()-box.y())*image_.height()/box.height()}};
}

void GameView::wheelEvent(QWheelEvent* event) {
    if (session_.empty() || image_.isNull()) return;
    const auto box=frameRect();
    if (box.isEmpty()) return;
    send({{"kind","wheel"},{"x",(event->position().x()-box.x())*image_.width()/box.width()},
          {"y",(event->position().y()-box.y())*image_.height()/box.height()},
          {"dx",event->angleDelta().x()/120.f},{"dy",event->angleDelta().y()/120.f}});
}

void GameView::releaseInput() { send({{"kind","reset"}}); }

void GameView::focusOutEvent(QFocusEvent* event) {
    releaseInput();
    QWidget::focusOutEvent(event);
}

}
