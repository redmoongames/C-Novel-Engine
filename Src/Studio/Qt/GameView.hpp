#pragma once

#include "Core/Project.hpp"

#include <QImage>
#include <QHash>
#include <QTimer>
#include <QWidget>

namespace cn::studio::qt {

class GameView final : public QWidget {
public:
    explicit GameView(QWidget* parent=nullptr);
    void start(fs::path session);
    void finish();
    void releaseInput();
    void receiveFrames(QByteArray bytes);
    void beginProfile();
    void finishProfile(Json* capture=nullptr);

protected:
    bool focusNextPrevChild(bool next) override;
    void paintEvent(QPaintEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void keyReleaseEvent(QKeyEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void focusOutEvent(QFocusEvent*) override;

private:
    QRectF frameRect() const;
    void poll();
    void send(Json event);
    bool sendKey(QKeyEvent*,bool down);
    void sendButton(QMouseEvent*,bool down);

    fs::path session_;
    QByteArray partialFrame_;
    QImage image_;
    struct Presentation {
        double decodeMs=0;
        std::optional<double> paintMs;
    };
    QHash<quint64,Presentation> presentation_;
    quint64 imageFrame_=0;
    bool profiling_=false;
    QTimer timer_;
    Json input_=Json::array();
    std::optional<Json> motion_;
    unsigned packet_=0;
};

}
