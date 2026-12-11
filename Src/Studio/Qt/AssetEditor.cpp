#include "Studio/Qt/AssetEditor.hpp"
#include "Studio/Qt/StudioTranslator.hpp"

#include "AI/LuaBehavior.hpp"
#include "AI/LuaGameplayModule.hpp"
#include "AI/LuaVm.hpp"
#include "Core/Interface.hpp"
#include "Core/Novel.hpp"
#include "Core/NovelView.hpp"
#include "Core/Prefab.hpp"
#include "Studio/Qt/NovelTextEditor.hpp"
#include "Studio/Qt/UiEditor.hpp"

#include <QGraphicsScene>
#include <QComboBox>
#include <QCompleter>
#include <QGraphicsPixmapItem>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QMenu>
#include <QRegularExpression>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
#include <QTextBlock>
#include <QVBoxLayout>
#include <QTextCursor>

#include <memory>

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

void AssetEditor::replaceSource(const std::string& text) {
    if (source()==text) return;
    auto cursor=source_->textCursor();
    cursor.beginEditBlock();
    cursor.select(QTextCursor::Document);
    cursor.insertText(QString::fromStdString(text));
    cursor.endEditBlock();
}

AssetEditor::AssetEditor(fs::path file,const Project& project,QWidget* parent,fs::path fallbackFont)
    :QWidget(parent),path(std::move(file)),root_(project.root()),manifest_(project.manifest),saved_(readText(path)),
     source_(path.extension()==".novel"?createNovelTextEditor(this):new QPlainTextEdit(this)) {
    setObjectName("assetEditor");
    source_->setObjectName("assetSource");
    source_->setPlainText(string(saved_));
    auto* layout=new QVBoxLayout(this);
    connect(source_,&QPlainTextEdit::textChanged,this,[this]{ if (changed) changed(); });
    connect(source_->document(),&QTextDocument::undoAvailable,this,[this]{ if (changed) changed(); });
    connect(source_->document(),&QTextDocument::redoAvailable,this,[this]{ if (changed) changed(); });
    if (path.extension()==".rcss" || path.extension()==".lua" || path.extension()==".prefab" || path.extension()==".blueprint" ||
        path.filename().string().ends_with(novelCastSuffix)) {
        layout->addWidget(source_);
        if (path.extension()==".lua") {
            auto* status=new QLabel(this);
            status->setWordWrap(true);
            status->setTextFormat(Qt::PlainText);
            status->setTextInteractionFlags(Qt::TextSelectableByMouse);
            status->setObjectName("luaBehaviorStatus");
            auto* checks=new QHBoxLayout;
            auto* gameplay=new QPushButton(tr("Проверить игровой скрипт"),this);
            auto* behavior=new QPushButton(tr("Проверить поведение Lua"),this);
            gameplay->setObjectName("validateLuaGameplay");
            behavior->setObjectName("validateLuaBehavior");
            checks->addWidget(gameplay);
            checks->addWidget(behavior);
            layout->addLayout(checks);
            layout->addWidget(status);
            connect(source_,&QPlainTextEdit::textChanged,status,&QLabel::clear);
            const auto validate=[this,status](bool gameplay){
                try {
                    const auto draft=source();
                    if (gameplay) {
                        LuaVm vm;
                        loadLuaGameplayModule(vm,path,&draft);
                        status->setText(tr("Player может загрузить этот игровой скрипт."));
                    } else {
                        LuaBehavior script(path,&draft);
                        status->setText(tr("Player может загрузить этот модуль поведения."));
                    }
                } catch (const std::exception& failure) {
                    status->setText(studioDiagnostic(failure.what()));
                }
            };
            connect(gameplay,&QPushButton::clicked,this,[validate]{ validate(true); });
            connect(behavior,&QPushButton::clicked,this,[validate]{ validate(false); });
        }
        return;
    }
    if (path.extension()==".ui" || path.extension()==".rml") {
        ui_=new UiEditor(path,project,fallbackFont,source_,this);
        ui_->sourceOverrides=[this]{ return sourceOverrides?sourceOverrides():UiSources{}; };
        ui_->openStyle=[this](const fs::path& file){ if (openStyle) openStyle(file); };
        ui_->editStyle=[this](const fs::path& file,const std::string& before,const std::string& after){
            if (editStyle) editStyle(file,before,after);
        };
        layout->addWidget(ui_);
        return;
    }

    preview_=new QGraphicsScene(0,0,480,270,this);
    auto* render=new QPushButton(this);
    render->setObjectName("previewNovelFromCursor");
    auto* cursorPlay=new QPushButton(tr("Играть с курсора"),this);
    cursorPlay->setObjectName("playNovelFromCursor");
    auto* play=new QPushButton(tr("Запустить с метки…"),this);
    play->setObjectName("playNovelFromLabel");
    auto* view=new QGraphicsView(preview_,this);
    auto* split=new QSplitter(Qt::Vertical,this);
    split->addWidget(source_);
    split->addWidget(view);
    auto* tools=new QHBoxLayout;
    tools->addWidget(render);
    tools->addWidget(cursorPlay);
    tools->addWidget(play);
    auto* delivery=new QPushButton(tr("Подача текста…"),this);
    tools->addWidget(delivery);
    auto* sampleLine=new QPushButton(tr("Проиграть реплику"),this);
    tools->addWidget(sampleLine);
    connect(delivery,&QPushButton::clicked,this,[this] {
        if (editNovelDelivery) editNovelDelivery(source_->textCursor().blockNumber()+1);
    });
    connect(sampleLine,&QPushButton::clicked,this,[this] {
        if (previewNovelLine) previewNovelLine(source_->textCursor().blockNumber()+1,false);
    });
    source_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(source_,&QPlainTextEdit::customContextMenuRequested,this,[this](const QPoint& position) {
        std::unique_ptr<QMenu> menu(source_->createStandardContextMenu());
        auto cursor=source_->textCursor();
        const auto block=source_->document()->findBlock(cursor.selectionStart());
        const auto fragment=cursor.selectedText();
        static const QRegularExpression quoted(QStringLiteral(R"novel("(?:\\.|[^"\\])*")novel"));
        auto tokens=quoted.globalMatch(block.text());
        bool canStyle=false;
        if (!fragment.isEmpty() && !fragment.contains(u'[') && !fragment.contains(u']'))
            while (tokens.hasNext()) {
                const auto token=tokens.next();
                if (cursor.selectionStart()>block.position()+token.capturedStart() &&
                    cursor.selectionEnd()<block.position()+token.capturedEnd()) {
                    canStyle=true;
                    break;
                }
            }
        if (canStyle && chooseNovelAccent && isTextNovel(source())) {
            menu->addSeparator();
            menu->addAction(tr("Цвет фрагмента…"),this,[this,cursor,fragment]() mutable {
                const auto style=chooseNovelAccent();
                if (!style.empty()) cursor.insertText(QStringLiteral("[style=%1]%2[/style]").arg(string(style),fragment));
            });
        }
        menu->exec(source_->viewport()->mapToGlobal(position));
    });
    tools->addStretch();
    layout->addLayout(tools);
    auto* navigation=new QHBoxLayout;
    auto* chapters=new QComboBox(this);
    chapters->setObjectName("novelChapters");
    auto* labels=new QComboBox(this);
    labels->setObjectName("novelLabels");
    labels->setEditable(true);
    labels->setInsertPolicy(QComboBox::NoInsert);
    labels->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    labels->setMinimumContentsLength(18);
    labels->completer()->setFilterMode(Qt::MatchContains);
    auto* definition=new QPushButton(tr("К метке"),this);
    definition->setObjectName("novelGoToLabel");
    auto* references=new QComboBox(this);
    references->setObjectName("novelLabelReferences");
    auto* diagnostic=new QPushButton(this);
    diagnostic->setObjectName("novelSourceDiagnostic");
    diagnostic->setVisible(false);
    navigation->addWidget(chapters);
    navigation->addWidget(labels);
    navigation->addWidget(definition);
    navigation->addWidget(references,1);
    layout->addLayout(navigation);
    layout->addWidget(diagnostic);
    layout->addWidget(split,1);
    const auto goToLine=[this](int line) { this->goToLine(line); };
    auto program=std::make_shared<std::optional<NovelProgram>>();
    auto labelChapters=std::make_shared<std::map<std::string,QString,std::less<>>>();
    const auto refreshReferences=[labels,references,program] {
        references->clear();
        references->addItem(AssetEditor::tr("Входящие переходы"),0);
        if (!*program) return;
        const auto name=labels->currentText().toStdString();
        for (const auto& instruction:(*program)->instructions)
            if ((instruction.kind==NovelInstruction::Kind::Jump || instruction.kind==NovelInstruction::Kind::Call) &&
                instruction.name==name)
                references->addItem(AssetEditor::tr("Строка %1").arg(instruction.line),instruction.line);
    };
    const auto filterLabels=[chapters,labels,program,labelChapters,refreshReferences] {
        const auto selection=labels->currentText();
        const auto chapter=chapters->currentData().toString();
        const QSignalBlocker blocker(labels);
        labels->clear();
        if (*program) {
            for (const auto& label:(*program)->labels)
                if (chapter.isEmpty() || labelChapters->at(label)==chapter) labels->addItem(string(label));
            const auto index=labels->findText(selection);
            if (index>=0) labels->setCurrentIndex(index);
        }
        refreshReferences();
    };
    const auto refreshIndex=[this,chapters,labels,definition,references,diagnostic,program,labelChapters,filterLabels,delivery,sampleLine] {
        const auto text=source();
        const auto previousChapter=chapters->currentData();
        program->reset();
        labelChapters->clear();
        const QSignalBlocker blocker(chapters);
        chapters->clear();
        chapters->addItem(tr("Все главы"),QString{});
        chapters->hide();
        diagnostic->setVisible(false);
        const bool textual=isTextNovel(text);
        delivery->setVisible(textual);
        sampleLine->setVisible(textual);
        for (auto* control:std::array<QWidget*,3>{labels,definition,references}) control->setVisible(textual);
        if (!textual) return;
        try {
            program->emplace(compileProjectNovel(text,path,readJson(manifest_)));
            const auto rows=string(text).split('\n');
            QString chapter;
            qsizetype row=0;
            for (const auto& label:(*program)->labels) {
                for (;row<(*program)->labelLines.at(label)-1 && row<rows.size();++row) {
                    const auto comment=rows[row].trimmed();
                    if (!comment.startsWith("# chapter:")) continue;
                    chapter=comment.mid(10).trimmed();
                    if (!chapter.isEmpty() && chapters->findData(chapter)<0) chapters->addItem(chapter,chapter);
                }
                labelChapters->emplace(label,chapter);
            }
            chapters->setCurrentIndex(std::max(0,chapters->findData(previousChapter)));
            chapters->setVisible(chapters->count()>1);
        } catch (const NovelSourceError& issue) {
            diagnostic->setText(tr("Строка %1 · %2").arg(issue.line).arg(string(issue.detail)));
            diagnostic->setProperty("line",issue.line);
            diagnostic->setVisible(true);
        }
        filterLabels();
    };
    auto* indexTimer=new QTimer(this);
    indexTimer->setSingleShot(true);
    indexTimer->setInterval(200);
    connect(indexTimer,&QTimer::timeout,this,refreshIndex);
    connect(source_,&QPlainTextEdit::textChanged,this,[indexTimer]{indexTimer->start();});
    const auto goToLabel=[program,goToLine](const QString& name){
        if (!*program) return;
        const auto found=(*program)->labelLines.find(name.toStdString());
        if (found!=(*program)->labelLines.end()) goToLine(found->second);
    };
    connect(labels,&QComboBox::currentTextChanged,this,refreshReferences);
    connect(chapters,&QComboBox::currentIndexChanged,this,filterLabels);
    connect(definition,&QPushButton::clicked,this,[labels,goToLabel]{goToLabel(labels->currentText());});
    connect(references,&QComboBox::activated,this,[references,goToLine](int index){
        if (const auto line=references->itemData(index).toInt();line>0) goToLine(line);
    });
    connect(diagnostic,&QPushButton::clicked,this,[diagnostic,goToLine]{goToLine(diagnostic->property("line").toInt());});
    auto* goToDefinition=new QShortcut(QKeySequence(Qt::Key_F12),source_);
    goToDefinition->setContext(Qt::WidgetShortcut);
    connect(goToDefinition,&QShortcut::activated,this,[this,labels,goToLabel]{
        auto cursor=source_->textCursor();
        cursor.select(QTextCursor::WordUnderCursor);
        labels->setCurrentText(cursor.selectedText());
        goToLabel(cursor.selectedText());
    });
    refreshIndex();
    const auto refreshTools=[this,render,cursorPlay]{
        const bool text=isTextNovel(source());
        render->setText(text?tr("Кадр с курсора"):tr("Обновить предпросмотр"));
        cursorPlay->setVisible(text);
    };
    connect(source_,&QPlainTextEdit::textChanged,this,refreshTools);
    refreshTools();
    const auto cursorLine=[this]{ return source_->textCursor().blockNumber()+1; };
    connect(render,&QPushButton::clicked,this,[this,cursorLine]{
        if (isTextNovel(source()) && previewNovelLine) previewNovelLine(cursorLine(),true);
        else preview();
    });
    connect(cursorPlay,&QPushButton::clicked,this,[this,cursorLine]{
        if (previewNovelLine) previewNovelLine(cursorLine(),false);
    });
    connect(play,&QPushButton::clicked,this,[this]{ if (playNovel) playNovel(); });
    preview();
}

void AssetEditor::goToLine(int line) {
    const auto block=source_->document()->findBlockByNumber(line-1);
    if (block.isValid()) {
        source_->setTextCursor(QTextCursor(block));
        source_->centerCursor();
        source_->setFocus();
    }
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
    view->editStyle=[this](const fs::path& file,const std::string& before,const std::string& after){
        if (editStyle) editStyle(file,before,after);
    };
    return view;
}

std::optional<AssetEditor::SaveDraft> AssetEditor::prepareSave() const {
    if (!dirty()) return std::nullopt;
    if (readText(path)!=saved_) throw std::runtime_error("Asset was changed externally: "+path.string());
    auto text=source();
    if (path.extension()==".novel") {
        if (isTextNovel(text)) compileProjectNovel(text,path,readJson(manifest_));
        else readLegacyNovel(text);
    } else if (path.filename().string().ends_with(novelCastSuffix)) {
        readNovelCast(root_,Json::parse(text));
    } else if (path.extension()==".prefab") {
        const auto prefab=Json::parse(text);
        if (isNovelScreenPrefab(prefab)) readNovelScreenPrefab(root_,path,prefab);
        else if (isNovelMenuPrefab(prefab)) readNovelMenuPrefab(root_,path,prefab);
        else if (prefab.value("schema",0)!=1 || prefab.at("object").value("type",std::string{})!="Object")
            throw std::runtime_error("Invalid object prefab");
    } else if (path.extension()==".blueprint") {
        const auto data=Json::parse(text);
        if (data.value("schema",0)!=1 || data.value("id",std::string{}).empty() ||
            data.value("prefab",std::string{}).empty() || !data.at("materials").is_object())
            throw std::runtime_error("Invalid Blueprint");
    } else if (path.extension()!=".rcss" && path.extension()!=".lua") {
        interfaceElements(text,path);
    }
    return SaveDraft{saved_,std::move(text)};
}

void AssetEditor::markSaved(std::string content) {
    saved_=std::move(content);
    source_->document()->setModified(source()!=saved_);
    if (changed) changed();
}

void AssetEditor::save() {
    if (auto draft=prepareSave()) {
        writeText(path,draft->after);
        markSaved(std::move(draft->after));
    }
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

void AssetEditor::showNovelFrame(const fs::path& image) {
    const QPixmap picture(QString::fromStdU16String(image.u16string()));
    if (picture.isNull()) {
        showNovelMessage(tr("Не удалось открыть кадр предпросмотра"));
        return;
    }
    preview_->clear();
    auto* frame=preview_->addPixmap(picture.scaled(480,270,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    frame->setPos((480-frame->boundingRect().width())*.5,(270-frame->boundingRect().height())*.5);
}

void AssetEditor::showNovelMessage(const QString& message) {
    preview_->clear();
    textAt(preview_,message.toStdString(),QRectF(8,8,464,254));
}

void AssetEditor::drawNovel() {
    const auto text=source();
    if (isTextNovel(text)) {
        showNovelMessage(tr("Выберите строку сценария и нажмите «Кадр с курсора»."));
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
