#include "Studio/Qt/AssetEditor.hpp"

#include "Core/Interface.hpp"
#include "Studio/Qt/UiEditor.hpp"

#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QVBoxLayout>

#include <cmath>

namespace cn::studio::qt {
namespace {
QString string(const std::string& value) { return QString::fromStdString(value); }

const Json& firstNovelBlock(const Json& story) {
    if (!story.contains("blocks")) return story;
    const auto& blocks=story.at("blocks");
    for (const auto& [id,block] : blocks.items())
        if (!block.at("lines").is_array()) throw std::runtime_error(id+": lines must be an array");
    return blocks.at(story.at("entry").get<std::string>());
}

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
        return;
    }
    bool responsive=path.extension()==".ui";
    if (responsive) {
        try { responsive=uiDocument(path,saved_).version==2; }
        catch (const std::exception&) {}
    }
    if (responsive) {
        ui_=new UiEditor(path,project,fallbackFont,source_,this);
        ui_->sourceOverrides=[this]{ return sourceOverrides?sourceOverrides():UiSources{}; };
        ui_->openStyle=[this](const fs::path& file){ if (openStyle) openStyle(file); };
        layout->addWidget(ui_);
        return;
    }

    preview_=new QGraphicsScene(0,0,480,270,this);
    auto* render=new QPushButton(tr("Обновить предпросмотр"),this);
    auto* view=new QGraphicsView(preview_,this);
    auto* split=new QSplitter(Qt::Vertical,this);
    split->addWidget(source_);
    split->addWidget(view);
    layout->addWidget(render);
    layout->addWidget(split,1);
    connect(render,&QPushButton::clicked,this,[this]{ preview(); });
    preview();
}

bool AssetEditor::dirty() const { return source_->document()->isModified(); }
std::string AssetEditor::source() const { return source_->toPlainText().toStdString(); }
bool AssetEditor::canUndo() const { return source_->document()->isUndoAvailable(); }
bool AssetEditor::canRedo() const { return source_->document()->isRedoAvailable(); }
void AssetEditor::history(bool redo) { if (redo) source_->redo(); else source_->undo(); }
void AssetEditor::refreshUi() { if (ui_) ui_->refresh(); }

void AssetEditor::save() {
    if (!dirty()) return;
    if (readText(path)!=saved_) throw std::runtime_error("Asset was changed externally: "+path.string());
    const auto data=source_->toPlainText().toUtf8();
    if (path.extension()==".novel") {
        const auto script=Json::parse(data.constData());
        if (!firstNovelBlock(script).at("lines").is_array()) throw std::runtime_error("Novel lines must be an array");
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
        if (path.extension()==".novel") drawNovel();
        else drawRml();
    } catch (const std::exception& error) {
        preview_->clear();
        textAt(preview_,error.what(),QRectF(8,8,464,254));
    }
}

void AssetEditor::drawRml() {
    const auto data=source_->toPlainText().toUtf8();
    for (const auto& element : interfaceElements(std::string_view(data.constData(),data.size()),path)) {
        const QRectF bounds(element.bounds[0],element.bounds[1],element.bounds[2],element.bounds[3]);
        if (!std::isfinite(bounds.x()) || !std::isfinite(bounds.y()) || !std::isfinite(bounds.width()) ||
            !std::isfinite(bounds.height()) || bounds.width()>4096 || bounds.height()>4096) continue;
        if (element.tag=="img" && !element.text.empty()) {
            const auto image=QString::fromStdU16String(Project{root_/"project.cnproj",{}}.asset(element.text).u16string());
            const QPixmap picture(image);
            if (!picture.isNull())
                preview_->addPixmap(picture.scaled(bounds.size().toSize()))->setPos(bounds.topLeft());
        } else {
            auto fill=QBrush(Qt::NoBrush);
            if (const auto& bg=element.background) fill=QColor((*bg)[0],(*bg)[1],(*bg)[2],(*bg)[3]);
            preview_->addRect(bounds,QPen(QColor(108,124,145)),fill);
            if (element.tag!="div") textAt(preview_,element.text,bounds);
        }
    }
}

void AssetEditor::drawNovel() {
    const auto story=Json::parse(source_->toPlainText().toStdString());
    const auto& lines=firstNovelBlock(story).at("lines");
    if (!lines.is_array()) throw std::runtime_error("Novel lines must be an array");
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
