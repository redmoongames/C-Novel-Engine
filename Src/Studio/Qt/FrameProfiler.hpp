#pragma once

#include "Core/Project.hpp"

#include <QDialog>
#include <QElapsedTimer>
#include <QTimer>

class QLabel;
class QPushButton;
class QTableWidget;

namespace cn::studio::qt {

class FrameGraph;
class GameView;

class FrameProfiler final : public QDialog {
public:
    FrameProfiler(GameView& view,QWidget* parent);
    void setSession(fs::path session);
    void finishSession();

private:
    void record();
    void poll();
    void complete();
    void showCapture(Json capture);
    void showFrame(int index);
    void openCapture();
    void saveCapture();

    GameView& view_;
    FrameGraph* graph_;
    QPushButton* record_;
    QPushButton* peak_;
    QPushButton* save_;
    QLabel* status_;
    QLabel* summary_;
    QLabel* details_;
    QTableWidget* timings_;
    QTimer pollTimer_;
    QElapsedTimer recording_;
    fs::path session_,result_;
    std::uint64_t request_=0;
    Json capture_;
    int peakIndex_=0;
};

}
