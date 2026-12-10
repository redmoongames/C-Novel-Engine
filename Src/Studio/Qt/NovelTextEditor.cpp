#include "Studio/Qt/NovelTextEditor.hpp"

#include <QFontDatabase>
#include <QKeyEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextBlock>

namespace cn::studio::qt {
namespace {

class NovelHighlighter final : public QSyntaxHighlighter {
public:
    using QSyntaxHighlighter::QSyntaxHighlighter;

private:
    void highlightBlock(const QString& text) override {
        static const QRegularExpression tokens(QStringLiteral(
            R"novel("(?:\\.|[^"\\])*"?|#.*$|\b(?:character|image|label|scene|background|show|pose|animate|hide|portrait|voice|bgm|sfx|input|id|in|at|hop|for|with|cut|fade|crossfade|chapter|layer|alt|menu|if|else|not|disable|timeout|ending|matches|set|jump|call|from|return|load_scene)\b|\b(?:true|false)\b)novel"));
        auto occurrences=tokens.globalMatch(text);
        while (occurrences.hasNext()) {
            const auto match=occurrences.next();
            const auto first=match.capturedView().front();
            const auto color=first=='#'?QColor("#9aa5b2"):first=='"'?QColor("#a8d7a1"):QColor("#9fc9f7");
            setFormat(int(match.capturedStart()),int(match.capturedLength()),color);
        }
    }
};

class NovelTextEditor final : public QPlainTextEdit {
    class Gutter final : public QWidget {
    public:
        explicit Gutter(NovelTextEditor& editor):QWidget(&editor),editor_(editor) {}
    private:
        void paintEvent(QPaintEvent* event) override { editor_.paintNumbers(event->rect()); }
        NovelTextEditor& editor_;
    };

public:
    explicit NovelTextEditor(QWidget* parent):QPlainTextEdit(parent),gutter_(new Gutter(*this)) {
        setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        setTabStopDistance(fontMetrics().horizontalAdvance(' ')*4);
        new NovelHighlighter(document());
        connect(this,&QPlainTextEdit::blockCountChanged,this,[this]{ positionGutter(); });
        connect(this,&QPlainTextEdit::cursorPositionChanged,gutter_,qOverload<>(&QWidget::update));
        connect(this,&QPlainTextEdit::updateRequest,this,[this](const QRect& rect,int dy){
            if (dy) gutter_->scroll(0,dy);
            else gutter_->update(0,rect.y(),gutter_->width(),rect.height());
        });
        positionGutter();
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QPlainTextEdit::resizeEvent(event);
        positionGutter();
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->modifiers()==Qt::NoModifier) {
            if (event->key()==Qt::Key_Tab) {
                insertPlainText(QStringLiteral("    "));
                return;
            }
            if (event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter) {
                const auto cursor=textCursor();
                const auto before=cursor.block().text().left(cursor.positionInBlock());
                const auto first=before.indexOf(QRegularExpression(QStringLiteral("[^ ]")));
                auto indent=first<0?before:before.left(first);
                if (before.trimmed().endsWith(':')) indent+=QStringLiteral("    ");
                insertPlainText(QStringLiteral("\n")+indent);
                return;
            }
        }
        QPlainTextEdit::keyPressEvent(event);
    }

private:
    Gutter* gutter_;

    void positionGutter() {
        const auto digits=QString::number(blockCount()).size();
        const auto width=16+int(digits)*fontMetrics().horizontalAdvance('9');
        setViewportMargins(width,0,0,0);
        const auto rect=contentsRect();
        gutter_->setGeometry(rect.x(),rect.y(),width,rect.height());
        gutter_->update();
    }

    void paintNumbers(const QRect& exposed) {
        QPainter painter(gutter_);
        painter.fillRect(exposed,palette().alternateBase());
        const auto current=textCursor().blockNumber();
        for (auto block=firstVisibleBlock();block.isValid();block=block.next()) {
            const auto area=blockBoundingGeometry(block).translated(contentOffset());
            if (area.top()>exposed.bottom()) break;
            if (!block.isVisible() || area.bottom()<exposed.top()) continue;
            painter.setPen(current==block.blockNumber()?palette().text().color():QColor("#939da9"));
            const QRect label(0,qRound(area.top()),gutter_->width()-7,fontMetrics().height());
            painter.drawText(label,Qt::AlignRight|Qt::AlignVCenter,QString::number(block.blockNumber()+1));
        }
    }
};
}

QPlainTextEdit* createNovelTextEditor(QWidget* parent) {
    return new NovelTextEditor(parent);
}
}
