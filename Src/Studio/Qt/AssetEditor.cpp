#include "Studio/Qt/AssetEditor.hpp"

#include "AI/LuaBehavior.hpp"
#include "Core/Interface.hpp"
#include "Core/Novel.hpp"
#include "Studio/Qt/UiEditor.hpp"

#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QStringList>
#include <QVBoxLayout>

namespace cn::studio::qt {
namespace {
QString string(const std::string& value) { return QString::fromStdString(value); }

void textAt(QGraphicsScene* scene,const std::string& value,const QRectF& rect) {
    auto* label=scene->addText(string(value));
    label->setDefaultTextColor(Qt::white);
    label->setTextWidth(rect.width());
    label->setPos(rect.topLeft());
}
}

AssetEditor::AssetEditor(fs::path file,const Project& project,QWidget* parent,fs::path fallbackFont)
    :QWidget(parent),path(std::move(file)),root_(project.root()),saved_(readText(path)),source_(new QPlainTextEdit(this)) {
    setObjectName("assetEditor");
    source_->setObjectName("assetSource");
    source_->setPlainText(string(saved_));
    auto* layout=new QVBoxLayout(this);
    connect(source_,&QPlainTextEdit::textChanged,this,[this]{ if (changed) changed(); });
    connect(source_->document(),&QTextDocument::undoAvailable,this,[this]{ if (changed) changed(); });
    connect(source_->document(),&QTextDocument::redoAvailable,this,[this]{ if (changed) changed(); });
    if (path.extension()==".rcss" || path.extension()==".lua" || path.extension()==".prefab") {
        layout->addWidget(source_);
        if (path.extension()==".lua") {
            auto* diagnose=new QPushButton(tr("Проверить поведение Lua"),this);
            diagnose->setObjectName("validateLuaBehavior");
            auto* status=new QLabel(this);
            status->setWordWrap(true);
            status->setTextFormat(Qt::PlainText);
            status->setTextInteractionFlags(Qt::TextSelectableByMouse);
            status->setObjectName("luaBehaviorStatus");
            layout->addWidget(diagnose);
            layout->addWidget(status);
            connect(source_,&QPlainTextEdit::textChanged,status,&QLabel::clear);
            connect(diagnose,&QPushButton::clicked,this,[this,status]{
                try {
                    const auto draft=source();
                    LuaBehavior behavior(path,&draft);
                    status->setText(tr("Player может загрузить этот модуль поведения."));
                } catch (const std::exception& failure) {
                    status->setText(QString::fromUtf8(failure.what()));
                }
            });
        }
        return;
    }
    if (path.extension()==".ui" || path.extension()==".rml") {
        ui_=new UiEditor(path,project,fallbackFont,source_,this);
        ui_->sourceOverrides=[this]{ return sourceOverrides?sourceOverrides():UiSources{}; };
        ui_->openStyle=[this](const fs::path& file){ if (openStyle) openStyle(file); };
        layout->addWidget(ui_);
        return;
    }

    preview_=new QGraphicsScene(0,0,480,270,this);
    auto* render=new QPushButton(tr("Обновить предпросмотр"),this);
    auto* play=new QPushButton(tr("Запустить с метки…"),this);
    play->setObjectName("playNovelFromLabel");
    auto* view=new QGraphicsView(preview_,this);
    auto* split=new QSplitter(Qt::Vertical,this);
    split->addWidget(source_);
    split->addWidget(view);
    layout->addWidget(render);
    layout->addWidget(play);
    layout->addWidget(split,1);
    connect(render,&QPushButton::clicked,this,[this]{ preview(); });
    connect(play,&QPushButton::clicked,this,[this]{ if (playNovel) playNovel(); });
    preview();
}

bool AssetEditor::dirty() const { return source_->document()->isModified(); }
std::string AssetEditor::source() const { return source_->toPlainText().toStdString(); }
bool AssetEditor::canUndo() const { return source_->document()->isUndoAvailable(); }
bool AssetEditor::canRedo() const { return source_->document()->isRedoAvailable(); }
void AssetEditor::history(bool redo) { if (redo) source_->redo(); else source_->undo(); }
void AssetEditor::refreshUi() { if (ui_) ui_->refresh(); }

UiEditor* AssetEditor::createUiView(const Project& project,const fs::path& fallbackFont,QWidget* parent) {
    auto* source=new QPlainTextEdit(parent);
    source->setObjectName("assetSource");
    source->setDocument(source_->document());
    auto* view=new UiEditor(path,project,fallbackFont,source,parent,true);
    view->sourceOverrides=[this]{ return sourceOverrides?sourceOverrides():UiSources{}; };
    view->openStyle=[this](const fs::path& file){ if (openStyle) openStyle(file); };
    return view;
}

void AssetEditor::save() {
    if (!dirty()) return;
    if (readText(path)!=saved_) throw std::runtime_error("Asset was changed externally: "+path.string());
    const auto data=source_->toPlainText().toUtf8();
    if (path.extension()==".novel") {
        const std::string_view text(data.constData(),data.size());
        if (isTextNovel(text)) compileNovel(text,path);
        else readLegacyNovel(text);
    } else if (path.extension()==".prefab") {
        const auto prefab=Json::parse(data.constData());
        if (prefab.value("schema",0)!=1 || prefab.at("object").value("type",std::string{})!="Object")
            throw std::runtime_error("Invalid object prefab");
    } else if (path.extension()!=".rcss" && path.extension()!=".lua") {
        interfaceElements(std::string_view(data.constData(),data.size()),path);
    }
    writeText(path,std::string_view(data.constData(),data.size()));
    saved_=readText(path);
    source_->document()->setModified(false);
    if (changed) changed();
}

void AssetEditor::preview() {
    preview_->clear();
    preview_->setBackgroundBrush(QColor(34,39,49));
    try {
        drawNovel();
    } catch (const std::exception& error) {
        preview_->clear();
        textAt(preview_,error.what(),QRectF(8,8,464,254));
    }
}

void AssetEditor::drawNovel() {
    const auto text=source();
    if (isTextNovel(text)) {
        const auto program=compileNovel(text,path);
        QStringList labels;
        for (const auto& label:program.labels) labels << string(label);
        textAt(preview_,tr("Метки: %1").arg(labels.join(", ")).toStdString(),QRectF(8,8,464,254));
        return;
    }
    const auto story=readLegacyNovel(text);
    const auto& block=story.contains("blocks")?story.at("blocks").at(story.at("entry").get<std::string>()):story;
    const auto& lines=block.at("lines");
    if (lines.empty()) return;
    const auto& line=lines.front();
    const auto artwork=line.value("artwork",std::string{});
    if (!artwork.empty()) {
        QPixmap picture(QString::fromStdU16String(Project{root_/"project.cnproj",{}}.asset(artwork).u16string()));
        if (!picture.isNull()) preview_->addPixmap(picture.scaled(480,270));
    }
    const QRectF box(14,168,452,89);
    preview_->addRect(box,QPen(QColor(108,124,145)),QBrush(QColor(24,28,34,220)));
    textAt(preview_,line.value("speaker",std::string{})+"\n"+line.value("text",std::string{}),box.adjusted(8,6,-8,-6));
}

}
