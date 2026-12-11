#pragma once

#include "Core/Project.hpp"

#include <QImage>
#include <QHash>
#include <QTimer>
#include <QPointer>
#include <QWidget>

class QDialog;
class QLabel;
class QPlainTextEdit;
class QTreeWidget;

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
    std::uint64_t requestUiInspection(std::optional<QPointF> point={});
    Json uiInspection(std::uint64_t id);
    void openUiInspector();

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
    void updateUiInspector();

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
    QPointer<QDialog> uiInspector_;
    QLabel* uiInspectionSummary_=nullptr;
    QTreeWidget* uiInspectionTree_=nullptr;
    QPlainTextEdit* uiInspectionDetails_=nullptr;
    std::uint64_t uiInspectionId_=0,uiInspectionShown_=0;
    QSizeF uiInspectionSceneSize_;
    QRectF uiInspectionHighlight_;
    bool pickUi_=false;
};

}
