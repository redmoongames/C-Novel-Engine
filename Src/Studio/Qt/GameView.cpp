#include "Studio/Qt/GameView.hpp"

#include <SDL3/SDL.h>

#include <QFocusEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QtEndian>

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
    update();
}

void GameView::finish() {
    timer_.stop();
    session_.clear();
    image_={};
    frames_.clear();
    setProperty("hasFrame",false);
    input_.clear();
    motion_.reset();
    packet_=0;
    update();
}

QRect GameView::frameRect() const {
    const auto size=image_.size().scaled(this->size(),Qt::KeepAspectRatio);
    return {{(width()-size.width())/2,(height()-size.height())/2},size};
}

void GameView::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(),QColor(21,21,23));
    if (!image_.isNull()) painter.drawImage(frameRect(),image_);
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
}

void GameView::receiveFrames(QByteArray bytes) {
    if (session_.empty()) return;
    frames_.append(bytes);
    qsizetype start=0,end=0;
    for (;;) {
        const auto sync=frames_.indexOf("CNF1",end);
        if (sync<0) {
            frames_.remove(0,std::max(end,frames_.size()-3));
            return;
        }
        end=sync;
        if (frames_.size()-end<8) break;
        const auto size=qFromBigEndian<quint32>(frames_.constData()+end+4);
        if (size==0 || size>64*1024*1024) { ++end; continue; }
        if (frames_.size()-end-8<size) break;
        start=end+8;
        end=start+size;
        // Only decode the latest complete frame within this batch.
        const auto next=frames_.indexOf("CNF1",end);
        if (next>=0 && frames_.size()-next>=8) {
            const auto nextSize=qFromBigEndian<quint32>(frames_.constData()+next+4);
            if (nextSize>0 && nextSize<=64*1024*1024 && frames_.size()-next-8>=nextSize) continue;
        }
        QImage nextImage=QImage::fromData(reinterpret_cast<const uchar*>(frames_.constData()+start),size,"BMP");
        if (!nextImage.isNull()) {
            image_=std::move(nextImage);
            setProperty("hasFrame",true);
            update();
        }
    }
    frames_.remove(0,end);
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
    if (down && !box.contains(point.toPoint())) return;
    const auto button=event->button()==Qt::LeftButton?SDL_BUTTON_LEFT:
        event->button()==Qt::RightButton?SDL_BUTTON_RIGHT:SDL_BUTTON_MIDDLE;
    send({{"kind",down?"press":"release"},{"button",button},
          {"x",(point.x()-box.x())*image_.width()/box.width()},
          {"y",(point.y()-box.y())*image_.height()/box.height()}});
}

void GameView::mousePressEvent(QMouseEvent* event) {
    setFocus(Qt::MouseFocusReason);
    sendButton(event,true);
}

void GameView::mouseReleaseEvent(QMouseEvent* event) { sendButton(event,false); }

void GameView::mouseMoveEvent(QMouseEvent* event) {
    if (session_.empty() || image_.isNull()) return;
    const auto box=frameRect();
    motion_=Json{{"kind","motion"},{"x",(event->position().x()-box.x())*image_.width()/box.width()},
                   {"y",(event->position().y()-box.y())*image_.height()/box.height()}};
}

void GameView::wheelEvent(QWheelEvent* event) {
    if (session_.empty() || image_.isNull()) return;
    const auto box=frameRect();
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
