#include "Studio/Qt/UiEditor.hpp"

#include "Core/Gameplay.hpp"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QDropEvent>
#include <QFormLayout>
#include <QGraphicsPixmapItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTextBlock>
#include <QTreeWidget>
#include <QWheelEvent>
#include <QVBoxLayout>

namespace cn::studio::qt {
namespace {
QString string(const std::string& value) { return QString::fromStdString(value); }

const auto roleKey=Qt::UserRole;

QString nodePath(QDomElement element) {
    QStringList indices;
    for (;!element.isNull() && element.parentNode().isElement();element=element.parentNode().toElement()) {
        int position=0;
        for (auto sibling=element.previousSiblingElement();!sibling.isNull();sibling=sibling.previousSiblingElement())
            ++position;
        indices.prepend(QString::number(position));
    }
    return indices.join('/');
}

QDomElement elementAt(const QDomDocument& markup,const QString& path) {
    auto element=markup.documentElement();
    if (path.isEmpty()) return element;
    for (const auto& segment : path.split('/')) {
        element=element.firstChildElement();
        for (int position=0;position<segment.toInt();++position) element=element.nextSiblingElement();
    }
    return element;
}

QStringList declarations(const QString& style) {
    QStringList items;
    int start=0,depth=0;
    QChar quote;
    bool escaped=false;
    for (int i=0;i<style.size();++i) {
        const auto c=style[i];
        if (escaped) { escaped=false; continue; }
        if (c=='\\') { escaped=true; continue; }
        if (!quote.isNull()) {
            if (c==quote) quote={};
            continue;
        }
        if (c=='\'' || c=='"') quote=c;
        else if (c=='(') ++depth;
        else if (c==')' && depth) --depth;
        else if (c==';' && !depth) {
            items.append(style.mid(start,i-start).trimmed());
            start=i+1;
        }
    }
    items.append(style.mid(start).trimmed());
    items.removeAll(QString{});
    return items;
}

QString styleValue(const QDomElement& element,const QString& name) {
    const auto items=declarations(element.attribute("style"));
    for (auto iter=items.crbegin();iter!=items.crend();++iter)
        if (iter->section(':',0,0).trimmed()==name) return iter->section(':',1).trimmed();
    return {};
}

void setInlineStyle(QDomElement& element,const QString& name,const QString& value) {
    auto items=declarations(element.attribute("style"));
    items.removeIf([&](const auto& item){ return item.section(':',0,0).trimmed()==name; });
    if (!value.isEmpty()) items.append(name+": "+value);
    if (items.isEmpty()) element.removeAttribute("style");
    else element.setAttribute("style",items.join("; ")+';');
}

class LayoutTree final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
    std::function<void(const QString&,const QString&,bool,bool)> move;
protected:
    void dropEvent(QDropEvent* event) override {
        const auto* from=currentItem();
        const auto* to=itemAt(event->position().toPoint());
        const auto where=dropIndicatorPosition();
        if (from && to && from!=to && move) {
            move(from->data(0,roleKey).toString(),to->data(0,roleKey).toString(),
                 where==OnItem,where==BelowItem);
            event->acceptProposedAction();
        }
    }
};

SDL_Keymod previewModifiers(Qt::KeyboardModifiers keys) {
    unsigned result=0;
    if (keys.testFlag(Qt::ShiftModifier)) result|=SDL_KMOD_SHIFT;
    if (keys.testFlag(Qt::ControlModifier)) result|=SDL_KMOD_CTRL;
    if (keys.testFlag(Qt::AltModifier)) result|=SDL_KMOD_ALT;
    if (keys.testFlag(Qt::MetaModifier)) result|=SDL_KMOD_GUI;
    return static_cast<SDL_Keymod>(result);
}

SDL_Scancode previewKey(int key) {
    if (key>=Qt::Key_A && key<=Qt::Key_Z) return SDL_Scancode(SDL_SCANCODE_A+key-Qt::Key_A);
    if (key>=Qt::Key_1 && key<=Qt::Key_9) return SDL_Scancode(SDL_SCANCODE_1+key-Qt::Key_1);
    switch (key) {
        case Qt::Key_0: return SDL_SCANCODE_0;
        case Qt::Key_Tab: case Qt::Key_Backtab: return SDL_SCANCODE_TAB;
        case Qt::Key_Return: case Qt::Key_Enter: return SDL_SCANCODE_RETURN;
        case Qt::Key_Space: return SDL_SCANCODE_SPACE;
        case Qt::Key_F10: return SDL_SCANCODE_F10;
        case Qt::Key_Escape: return SDL_SCANCODE_ESCAPE;
        case Qt::Key_Backspace: return SDL_SCANCODE_BACKSPACE;
        case Qt::Key_Delete: return SDL_SCANCODE_DELETE;
        case Qt::Key_Left: return SDL_SCANCODE_LEFT;
        case Qt::Key_Right: return SDL_SCANCODE_RIGHT;
        case Qt::Key_Up: return SDL_SCANCODE_UP;
        case Qt::Key_Down: return SDL_SCANCODE_DOWN;
        default: return SDL_SCANCODE_UNKNOWN;
    }
}

class PreviewView final : public QGraphicsView {
public:
    using QGraphicsView::QGraphicsView;
    std::function<void(QPointF)> select;
    std::function<void(const SDL_Event&,QPointF,SDL_Keymod)> input;
    bool interactive=false;

protected:
    void resizeEvent(QResizeEvent* event) override {
        QGraphicsView::resizeEvent(event);
        if (!sceneRect().isEmpty()) fitInView(sceneRect(),Qt::KeepAspectRatio);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (interactive) { setFocus(); button(event,SDL_EVENT_MOUSE_BUTTON_DOWN); return; }
        if (event->button()==Qt::LeftButton && select) select(mapToScene(event->position().toPoint()));
        QGraphicsView::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (interactive) { button(event,SDL_EVENT_MOUSE_BUTTON_UP); return; }
        QGraphicsView::mouseReleaseEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (!interactive || !input) { QGraphicsView::mouseMoveEvent(event); return; }
        SDL_Event value{};
        value.type=SDL_EVENT_MOUSE_MOTION;
        input(value,mapToScene(event->position().toPoint()),previewModifiers(event->modifiers()));
    }
    void wheelEvent(QWheelEvent* event) override {
        if (!interactive || !input) { QGraphicsView::wheelEvent(event); return; }
        SDL_Event value{};
        value.type=SDL_EVENT_MOUSE_WHEEL;
        value.wheel.x=event->angleDelta().x()/120.f;
        value.wheel.y=event->angleDelta().y()/120.f;
        input(value,mapToScene(event->position().toPoint()),previewModifiers(event->modifiers()));
        event->accept();
    }
    void leaveEvent(QEvent* event) override {
        if (interactive && input) {
            SDL_Event value{};
            value.type=SDL_EVENT_WINDOW_MOUSE_LEAVE;
            input(value,{},SDL_KMOD_NONE);
        }
        QGraphicsView::leaveEvent(event);
    }
    bool event(QEvent* event) override {
        if (interactive && input && (event->type()==QEvent::KeyPress || event->type()==QEvent::KeyRelease)) {
            const auto* key=static_cast<QKeyEvent*>(event);
            SDL_Event value{};
            value.type=event->type()==QEvent::KeyPress?SDL_EVENT_KEY_DOWN:SDL_EVENT_KEY_UP;
            value.key.scancode=previewKey(key->key());
            value.key.repeat=key->isAutoRepeat();
            value.key.mod=previewModifiers(key->modifiers());
            input(value,{},value.key.mod);
            if (event->type()==QEvent::KeyPress && !key->text().isEmpty() && key->text().at(0).isPrint() &&
                !(key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) &&
                key->key()!=Qt::Key_Return && key->key()!=Qt::Key_Enter) {
                const auto text=key->text().toUtf8();
                value={};
                value.type=SDL_EVENT_TEXT_INPUT;
                value.text.text=text.constData();
                input(value,{},SDL_KMOD_NONE);
            }
            return true;
        }
        return QGraphicsView::event(event);
    }

private:
    void button(QMouseEvent* event,Uint32 type) {
        if (!input) return;
        SDL_Event value{};
        value.type=type;
        value.button.button=event->button()==Qt::LeftButton?SDL_BUTTON_LEFT:
            event->button()==Qt::RightButton?SDL_BUTTON_RIGHT:SDL_BUTTON_MIDDLE;
        input(value,mapToScene(event->position().toPoint()),previewModifiers(event->modifiers()));
        event->accept();
    }
};

QString previewKeyFor(const QDomElement& element) {
    const auto id=element.attribute("id");
    return id.isEmpty()?nodePath(element):"#"+id;
}

QString canvasSettingsPath(const fs::path& root) {
    return QString::fromStdU16String((root/".cnovels/QtUiPreview.ini").u16string());
}

QString canvasSettingsGroup(const fs::path& root,const fs::path& path) {
    return QString::fromLatin1(QCryptographicHash::hash(
        QString::fromStdU16String(path.lexically_relative(root).u16string()).toUtf8(),QCryptographicHash::Sha256).toHex());
}

bool enabled(const QDomElement& element) {
    return element.attribute("data-cn-enabled")!="false";
}

void setXmlAttribute(QDomElement& element,const QString& key,const QString& value) {
    if (value.isEmpty()) element.removeAttribute(key);
    else element.setAttribute(key,value);
}
}

struct UiEditor::Preview {
    std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> target;
    std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> renderer;
    ResponsiveUi ui;
    std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> background{nullptr,SDL_DestroyTexture};

    Preview(QSize resolution,const fs::path& root,const fs::path& font)
        :target(SDL_CreateSurface(resolution.width(),resolution.height(),SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface),
         renderer(target?SDL_CreateSoftwareRenderer(target.get()):nullptr,SDL_DestroyRenderer),
         ui(check(renderer.get()),root,font) {}

    static SDL_Renderer* check(SDL_Renderer* value) {
        if (!value) throw std::runtime_error(SDL_GetError());
        return value;
    }
};

UiEditor::UiEditor(const fs::path& file,const Project& project,const fs::path& font,QPlainTextEdit* source,QWidget* parent)
    :QWidget(parent),path_(file),root_(project.root()),font_(font),
     gameVariables_(variableDefaults(project.data)),
     language_(project.data.value("language",std::string{})),source_(source),tree_(new LayoutTree(this)),
     fields_(new QFormLayout),scene_(new QGraphicsScene(this)),view_(new PreviewView(scene_,this)),
     size_(new QComboBox(this)),state_(new QComboBox(this)),interactive_(new QCheckBox(tr("Проверка ввода"),this)),status_(new QLabel(this)) {
    try { translations_=uiTranslations(root_,language_); }
    catch (const std::exception&) { translations_=Json::object(); }
    if (project.data.contains("inventory") &&
        path_==project.asset(project.data.at("inventory").at("layout"))) inventoryCatalog_=readItemCatalog(project);
    setObjectName("uiEditor");
    auto* layout=new QVBoxLayout(this);
    layout->setContentsMargins(2,2,2,2);
    auto* tabs=new QTabWidget(this);
    tabs->setObjectName("uiEditorTabs");
    auto* design=new QWidget(tabs);
    auto* designLayout=new QVBoxLayout(design);
    designLayout->setContentsMargins(3,3,3,3);
    auto* split=new QSplitter(Qt::Horizontal,design);
    auto* hierarchy=new QWidget(split);
    auto* hierarchyLayout=new QVBoxLayout(hierarchy);
    hierarchyLayout->setContentsMargins(0,0,0,0);
    auto* add=new QPushButton(tr("Добавить элемент"),hierarchy);
    add->setObjectName("uiAddElement");
    auto* menu=new QMenu(add);
    for (const auto* kind : {"Container","Label","Image","Button","Progress Bar","Scroll View","Template"})
        menu->addAction(tr(kind),this,[this,kind]{ addElement(kind); });
    add->setMenu(menu);
    hierarchyLayout->addWidget(add);
    tree_->setObjectName("uiElementTree");
    tree_->setColumnCount(2);
    tree_->setHeaderLabels({tr("Элемент"),tr("В игре")});
    tree_->setColumnWidth(0,120);
    tree_->setDragDropMode(QAbstractItemView::InternalMove);
    hierarchyLayout->addWidget(tree_);
    static_cast<LayoutTree*>(tree_)->move=[this](const QString& from,const QString& to,bool inside,bool after){
        moveElement(from,to,inside,after);
    };
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tree_,&QTreeWidget::customContextMenuRequested,this,[this](const QPoint& point){
        auto* item=tree_->itemAt(point);
        if (!item) return;
        tree_->setCurrentItem(item);
        auto* actions=new QMenu(tree_);
        actions->setAttribute(Qt::WA_DeleteOnClose);
        const auto part=selected();
        if (part.tagName()!="rml") {
            const auto key=previewKeyFor(part);
            auto* show=actions->addAction(tr("Показать в предпросмотре"),this,[this,key]{ previewVisibility_[key]=true; rebuildTree(); refresh(); });
            auto* hide=actions->addAction(tr("Скрыть в предпросмотре"),this,[this,key]{ previewVisibility_[key]=false; rebuildTree(); refresh(); });
            auto* clear=actions->addAction(tr("Видимость по документу"),this,[this,key]{ previewVisibility_.remove(key); rebuildTree(); refresh(); });
            show->setObjectName("uiPreviewShow");
            hide->setObjectName("uiPreviewHide");
            clear->setObjectName("uiPreviewReset");
            clear->setEnabled(previewVisibility_.contains(key));
            actions->addSeparator();
        }
        auto* remove=actions->addAction(tr("Удалить элемент"),this,[this]{
            const auto part=selected();
            auto parent=part.parentNode();
            parent.removeChild(part);
            selection_=nodePath(parent.toElement());
            commit();
        });
        remove->setEnabled(!part.isNull() && part.tagName()!="rml" && part.tagName()!="body");
        actions->popup(tree_->viewport()->mapToGlobal(point));
    });
    split->addWidget(hierarchy);

    auto* canvas=new QWidget(split);
    auto* canvasLayout=new QVBoxLayout(canvas);
    canvasLayout->setContentsMargins(0,0,0,0);
    size_->setObjectName("uiViewportSize");
    size_->addItem("960 × 540",QSize(960,540));
    size_->addItem("640 × 480",QSize(640,480));
    size_->addItem("390 × 640",QSize(390,640));
    size_->addItem("960 × 540 @2x",QSize(1920,1080));
    size_->addItem(tr("Свой размер"),QSize{});
    {
        QSettings settings(canvasSettingsPath(root_),QSettings::IniFormat);
        settings.beginGroup(canvasSettingsGroup(root_,path_));
        const auto size=settings.value("size",customSize_).toSize();
        if (size.width()>=160 && size.width()<=3840 && size.height()>=120 && size.height()<=2160) customSize_=size;
        const auto background=settings.value("background",background_).value<QColor>();
        if (background.isValid()) background_=background;
        backgroundImage_=settings.value("backgroundImage").toString();
        if (settings.value("customRpgData",false).toBool()) {
            previewRpgVariables_=Json{{"orbs",settings.value("orbs",12).toInt()},{"stars",settings.value("stars",2).toInt()},
                {"lives",settings.value("lives",3).toInt()},{"max_lives",settings.value("maxLives",5).toInt()}};
            if (previewRpgVariables_->at("lives")==-1) previewRpgVariables_->erase("lives");
        }
        customDensity_=std::clamp(settings.value("density",customDensity_).toFloat(),.5f,3.f);
        size_->setCurrentIndex(std::clamp(settings.value("preset",0).toInt(),0,size_->count()-1));
    }
    auto* viewportTools=new QHBoxLayout;
    viewportTools->addWidget(size_);
    state_->setObjectName("uiPreviewState");
    state_->addItem(tr("Обычное"),QString{});
    state_->addItem(tr("Наведение"),"hover");
    state_->addItem(tr("Фокус"),"focus");
    state_->addItem(tr("Нажатие"),"active");
    state_->setToolTip(tr("Состояние выделенного элемента в предпросмотре"));
    viewportTools->addWidget(state_);
    auto* options=new QPushButton(tr("Холст…"),canvas);
    options->setObjectName("uiCanvasSettings");
    viewportTools->addWidget(options);
    viewportTools->addStretch();
    canvasLayout->addLayout(viewportTools);
    interactive_->setObjectName("uiInteractivePreview");
    interactive_->setToolTip(tr("Проверять кнопки и прокрутку на холсте"));
    canvasLayout->addWidget(interactive_,0,Qt::AlignLeft);
    connect(options,&QPushButton::clicked,this,[this]{ canvasSettings(); });
    view_->setObjectName("uiPreview");
    view_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view_->setMouseTracking(true);
    view_->viewport()->setMouseTracking(true);
    canvasLayout->addWidget(view_,1);
    split->addWidget(canvas);

    auto* inspector=new QScrollArea(split);
    inspector->setObjectName("uiElementInspector");
    inspector->setWidgetResizable(true);
    auto* content=new QWidget(inspector);
    content->setLayout(fields_);
    fields_->setRowWrapPolicy(QFormLayout::WrapLongRows);
    inspector->setWidget(content);
    split->addWidget(inspector);
    split->setStretchFactor(1,1);
    split->setSizes({164,500,260});
    designLayout->addWidget(split,1);
    tabs->addTab(design,tr("Вёрстка"));
    tabs->addTab(source_,tr("XML"));
    layout->addWidget(tabs,1);
    status_->setObjectName("uiEditorStatus");
    status_->setWordWrap(true);
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    status_->hide();
    layout->addWidget(status_);

    update_.setSingleShot(true);
    update_.setInterval(160);
    connect(&update_,&QTimer::timeout,this,[this]{ reload(); });
    connect(source_,&QPlainTextEdit::textChanged,this,[this]{ refresh(); });
    connect(size_,&QComboBox::currentIndexChanged,this,[this]{ saveCanvasSettings(); refresh(); });
    connect(interactive_,&QCheckBox::toggled,this,[this](bool on){
        auto* view=static_cast<PreviewView*>(view_);
        view->interactive=on;
        state_->setEnabled(!on && !selected().attribute("id").isEmpty());
        if (on) view->setFocus();
        refresh();
    });
    static_cast<PreviewView*>(view_)->input=[this](const SDL_Event& event,QPointF position,SDL_Keymod modifiers){
        previewInput(event,position,modifiers);
    };
    connect(tree_,&QTreeWidget::itemChanged,this,[this](QTreeWidgetItem* item,int column){
        const auto path=item->data(0,roleKey).toString();
        if (column!=1 || !valid_ || path.isEmpty()) return;
        auto element=elementAt(markup_,path);
        if (element.isNull()) return;
        const bool active=item->checkState(1)==Qt::Checked;
        if (active==enabled(element)) return;
        if (active) element.removeAttribute("data-cn-enabled");
        else element.setAttribute("data-cn-enabled","false");
        selection_=path;
        // Recreate tree items after Qt has finished processing the checkbox event.
        const auto selectedPath=selection_;
        QTimer::singleShot(0,this,[this,selectedPath]{ selection_=selectedPath; commit(); });
    });
    connect(state_,&QComboBox::currentIndexChanged,this,[this]{ refresh(); });
    connect(tree_,&QTreeWidget::currentItemChanged,this,[this](const QTreeWidgetItem* item){
        if (!item) return;
        selection_=item->data(0,roleKey).toString();
        QTimer::singleShot(0,this,[this]{ inspect(); });
        if (state_->currentIndex()) refresh();
    });
    static_cast<PreviewView*>(view_)->select=[this](QPointF position){
        if (!preview_) return;
        const auto id=preview_->ui.hitId({float(position.x()),float(position.y())},true);
        if (!id) return;
        for (QTreeWidgetItemIterator iter(tree_);*iter;++iter) {
            const auto path=(*iter)->data(0,roleKey).toString();
            if (elementAt(markup_,path).attribute("id")==string(*id)) {
                tree_->setCurrentItem(*iter);
                tree_->scrollToItem(*iter);
                return;
            }
        }
    };
    refresh();
}

UiEditor::~UiEditor()=default;
void UiEditor::refresh() { update_.start(); }

void UiEditor::reload() {
    try {
        const auto source=source_->toPlainText();
        const auto document=uiDocument(path_,source.toStdString());
        if (document.version!=2) throw std::runtime_error("Visual layout requires UI version 2");
        QDomDocument parsed;
        const auto result=parsed.setContent(source,QDomDocument::ParseOption::PreserveSpacingOnlyNodes);
        if (!result) throw std::runtime_error(result.errorMessage.toStdString());
        if (parsed.toString()!=markup_.toString()) {
            markup_=parsed;
            rebuildTree();
        }
        valid_=true;
    } catch (const std::exception& error) {
        valid_=false;
        showError(QString::fromUtf8(error.what()));
        return;
    }
    try {
        render();
        showError({});
    } catch (const std::exception& error) {
        showError(QString::fromUtf8(error.what()));
    }
    inspect();
}

void UiEditor::showError(const QString& message) {
    status_->setText(message);
    status_->setVisible(!message.isEmpty());
    QList<QTextEdit::ExtraSelection> marks;
    const auto position=QRegularExpression(":(\\d+):(\\d+):").match(message);
    if (position.hasMatch()) {
        const auto line=source_->document()->findBlockByNumber(position.captured(1).toInt()-1);
        if (line.isValid()) {
            QTextEdit::ExtraSelection mark;
            mark.cursor=QTextCursor(line);
            mark.format.setBackground(QColor(132,49,60,130));
            mark.format.setProperty(QTextFormat::FullWidthSelection,true);
            marks.push_back(mark);
        }
    }
    source_->setExtraSelections(marks);
}

void UiEditor::render() {
    auto doc=uiDocument(path_,source_->toPlainText().toStdString());
    if (!interactive_->isChecked() && !previewVisibility_.isEmpty()) {
        auto preview=markup_.cloneNode(true).toDocument();
        const auto apply=[&](auto& self,QDomElement element)->void {
            const auto visibility=previewVisibility_.find(previewKeyFor(element));
            if (visibility!=previewVisibility_.end()) {
                if (*visibility) {
                    element.removeAttribute("data-cn-enabled");
                    element.removeAttribute("data-if");
                    element.removeAttribute("data-visible");
                    if (styleValue(element,"display")=="none") setInlineStyle(element,"display",{});
                    if (styleValue(element,"visibility")=="hidden") setInlineStyle(element,"visibility",{});
                } else element.setAttribute("data-cn-enabled","false");
            }
            for (auto child=element.firstChildElement();!child.isNull();child=child.nextSiblingElement())
                self(self,child);
        };
        auto body=preview.documentElement().firstChildElement("body");
        if (!body.isNull()) apply(apply,body);
        doc.source=preview.toString(-1).toStdString();
    }
    const auto preset=size_->currentData().toSize();
    const auto resolution=preset.isValid()?preset:customSize_;
    auto next=std::make_unique<Preview>(resolution,root_,font_);
    if (!backgroundImage_.isEmpty()) {
        const auto file=root_/fs::path(backgroundImage_.toStdU16String());
        if (containsPath(root_/"Assets",file)) {
            const QImage source(QString::fromStdU16String(file.u16string()));
            auto image=source.convertToFormat(QImage::Format_RGBA8888);
            if (!image.isNull()) {
                const std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
                    SDL_CreateSurfaceFrom(image.width(),image.height(),SDL_PIXELFORMAT_RGBA32,image.bits(),int(image.bytesPerLine())),
                    SDL_DestroySurface);
                if (surface) next->background.reset(SDL_CreateTextureFromSurface(next->renderer.get(),surface.get()));
            }
        }
    }
    if (sourceOverrides) next->ui.setSourceOverrides(sourceOverrides());
    UiState sample;
    sample.lives=3;
    sample.orbs=12;
    sample.hasLives=true;
    sample.hasOrbs=true;
    const auto translate=[this](const std::string& text){ return translations_.value(text,text); };
    if (doc.role==UiRole::Rpg) {
        const auto& variables=previewRpgVariables_?*previewRpgVariables_:gameVariables_;
        if (previewRpgVariables_ || variables.contains("orbs") || variables.contains("lives") || variables.contains("stars"))
            applyRpgUiVariables(sample,variables,Json::object(),translate("Encounter"));
    }
    next->ui.setLanguage(language_);
    next->ui.setTranslations(translate);
    sample.title=tr("Название игры").toStdString();
    sample.speaker=tr("Имя персонажа").toStdString();
    sample.text=tr("Пример реплики. Текст переносится, когда ширина окна меняется.").toStdString();
    sample.canContinue=true;
    sample.canResume=true;
    if (!inventoryCatalog_.layout.empty()) {
        Inventory previewInventory;
        int index=0;
        for (const auto& [id,item] : inventoryCatalog_.items) {
            if (!previewInventory.collect(inventoryCatalog_,ItemPickup{id},"preview",id)) continue;
            if (item.effect==ItemEffect::Lamp) previewInventory.move(inventoryCatalog_,index,Inventory::hand);
            else if (item.effect==ItemEffect::Flashlight) previewInventory.move(inventoryCatalog_,index,Inventory::head);
            else ++index;
        }
        applyInventoryUi(sample,inventoryCatalog_,previewInventory,0,-1,translate);
    }
    next->ui.setState(sample);
    next->ui.open("document",doc);
    if (!interactive_->isChecked())
        next->ui.setPreviewState(selected().attribute("id").toStdString(),state_->currentData().toString().toStdString());
    paintPreview(*next,true);
    preview_=std::move(next);
}

void UiEditor::paintPreview(Preview& preview,bool replace) {
    auto* renderer=preview.renderer.get();
    SDL_SetRenderDrawColor(renderer,background_.red(),background_.green(),background_.blue(),255);
    SDL_RenderClear(renderer);
    const auto& pixels=*preview.target;
    if (preview.background) {
        float width=0.f,height=0.f;
        SDL_GetTextureSize(preview.background.get(),&width,&height);
        if (width>0.f && height>0.f) {
            const auto scale=std::min(pixels.w/width,pixels.h/height);
            const SDL_FRect box{(pixels.w-width*scale)/2.f,(pixels.h-height*scale)/2.f,width*scale,height*scale};
            SDL_RenderTexture(renderer,preview.background.get(),nullptr,&box);
        }
    }
    const auto density=size_->currentIndex()==3?2.f:(size_->currentData().toSize().isValid()?1.f:customDensity_);
    preview.ui.render(pixels.w,pixels.h,density);
    SDL_RenderPresent(renderer);
    const auto diagnostics=preview.ui.takeDiagnostics();
    if (!diagnostics.empty()) throw std::runtime_error(diagnostics.front());
    const QImage view(static_cast<const uchar*>(pixels.pixels),pixels.w,pixels.h,pixels.pitch,QImage::Format_RGBA8888);
    const auto pixmap=QPixmap::fromImage(view);
    if (replace || !pixmap_) {
        scene_->clear();
        const auto bounds=QRectF(0,0,pixels.w,pixels.h);
        scene_->setSceneRect(bounds);
        pixmap_=scene_->addPixmap(pixmap);
        QPen border(QColor(119,184,255));
        border.setCosmetic(true);
        outline_=scene_->addRect({},border);
        outline_->hide();
        view_->fitInView(bounds,Qt::KeepAspectRatio);
    } else pixmap_->setPixmap(pixmap);
}

void UiEditor::previewInput(const SDL_Event& event,QPointF point,SDL_Keymod modifiers) {
    if (!preview_ || !interactive_->isChecked()) return;
    try {
        if (event.type==SDL_EVENT_KEY_DOWN || event.type==SDL_EVENT_KEY_UP || event.type==SDL_EVENT_TEXT_INPUT)
            preview_->ui.key(event);
        else preview_->ui.pointer(event,{float(point.x()),float(point.y())},modifiers);
        paintPreview(*preview_,false);
        const auto actions=preview_->ui.takeActions();
        if (!actions.empty()) {
            status_->setText(tr("Действие · %1").arg(string(actions.back())));
            status_->show();
        }
    } catch (const std::exception& error) { showError(QString::fromUtf8(error.what())); }
}

void UiEditor::saveCanvasSettings() const {
    QSettings settings(canvasSettingsPath(root_),QSettings::IniFormat);
    settings.beginGroup(canvasSettingsGroup(root_,path_));
    settings.setValue("preset",size_->currentIndex());
    settings.setValue("size",customSize_);
    settings.setValue("density",customDensity_);
    settings.setValue("background",background_);
    settings.setValue("backgroundImage",backgroundImage_);
    settings.setValue("customRpgData",previewRpgVariables_.has_value());
    if (previewRpgVariables_) {
        settings.setValue("orbs",previewRpgVariables_->value("orbs",0));
        settings.setValue("stars",previewRpgVariables_->value("stars",0));
        settings.setValue("lives",previewRpgVariables_->value("lives",-1));
        settings.setValue("maxLives",previewRpgVariables_->value("max_lives",5));
    }
}

void UiEditor::canvasSettings() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Холст предпросмотра"));
    auto* form=new QFormLayout(&dialog);
    auto* width=new QSpinBox(&dialog);
    auto* height=new QSpinBox(&dialog);
    auto* density=new QDoubleSpinBox(&dialog);
    width->setRange(160,3840);
    height->setRange(120,2160);
    density->setRange(.5,3);
    density->setSingleStep(.25);
    width->setValue(customSize_.width());
    height->setValue(customSize_.height());
    density->setValue(customDensity_);
    form->addRow(tr("Ширина, px"),width);
    form->addRow(tr("Высота, px"),height);
    form->addRow(tr("Масштаб dp"),density);
    auto background=background_;
    auto* color=new QPushButton(background.name(),&dialog);
    form->addRow(tr("Цвет фона"),color);
    auto image=backgroundImage_;
    auto* selectImage=new QPushButton(image.isEmpty()?tr("Выбрать изображение…"):image,&dialog);
    auto* clearImage=new QPushButton(tr("Убрать изображение"),&dialog);
    form->addRow(tr("Изображение проекта"),selectImage);
    form->addRow(QString{},clearImage);
    connect(selectImage,&QPushButton::clicked,&dialog,[&]{
        const auto asset=QFileDialog::getOpenFileName(&dialog,tr("Фон предпросмотра"),
            QString::fromStdU16String((root_/"Assets").u16string()),tr("Изображения (*.png *.jpg *.jpeg *.webp)"),
            nullptr,QFileDialog::DontUseNativeDialog);
        if (asset.isEmpty()) return;
        const fs::path file(asset.toStdU16String());
        if (!containsPath(root_/"Assets",file)) {
            selectImage->setToolTip(tr("Выберите изображение внутри Assets"));
            return;
        }
        image=QString::fromStdU16String(file.lexically_relative(root_).generic_u16string());
        selectImage->setText(image);
    });
    connect(clearImage,&QPushButton::clicked,&dialog,[&]{ image.clear(); selectImage->setText(tr("Выбрать изображение…")); });
    connect(color,&QPushButton::clicked,&dialog,[&]{
        const auto next=QColorDialog::getColor(background,&dialog,tr("Фон предпросмотра"),QColorDialog::DontUseNativeDialog);
        if (next.isValid()) { background=next; color->setText(background.name()); }
    });
    QCheckBox* customRpgData=nullptr;
    QSpinBox* orbs=nullptr;
    QSpinBox* stars=nullptr;
    QSpinBox* lives=nullptr;
    QSpinBox* maxLives=nullptr;
    if (markup_.documentElement().attribute("role")=="rpg") {
        const auto data=previewRpgVariables_.value_or(Json{{"orbs",12},{"stars",2},{"lives",3},{"max_lives",5}});
        customRpgData=new QCheckBox(tr("Тестовые значения RPG"),&dialog);
        customRpgData->setObjectName("uiRpgPreviewOverride");
        customRpgData->setChecked(previewRpgVariables_.has_value());
        form->addRow(customRpgData);
        const auto counter=[&](const QString& label,const char* name,int min,int max,int value) {
            auto* input=new QSpinBox(&dialog);
            input->setObjectName(name);
            input->setRange(min,max);
            input->setValue(value);
            input->setEnabled(customRpgData->isChecked());
            connect(customRpgData,&QCheckBox::toggled,input,&QWidget::setEnabled);
            form->addRow(label,input);
            return input;
        };
        orbs=counter(tr("Сферы"),"uiPreviewOrbs",0,999,data.value("orbs",0));
        stars=counter(tr("Звёзды"),"uiPreviewStars",0,999,data.value("stars",0));
        lives=counter(tr("Здоровье"),"uiPreviewLives",-1,100,data.value("lives",-1));
        lives->setSpecialValueText(tr("Вне боя"));
        maxLives=counter(tr("Макс. здоровье"),"uiPreviewMaxLives",1,100,data.value("max_lives",5));
    }
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    form->addRow(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if (dialog.exec()!=QDialog::Accepted) return;
    const QSize next(width->value(),height->value());
    if (next!=customSize_ || density->value()!=customDensity_) size_->setCurrentIndex(size_->count()-1);
    customSize_=next;
    customDensity_=float(density->value());
    background_=background;
    backgroundImage_=image;
    if (customRpgData) {
        previewRpgVariables_.reset();
        if (customRpgData->isChecked()) {
            previewRpgVariables_=Json{{"orbs",orbs->value()},{"stars",stars->value()},{"max_lives",maxLives->value()}};
            if (lives->value()>=0) (*previewRpgVariables_)["lives"]=lives->value();
        }
    }
    saveCanvasSettings();
    refresh();
}

void UiEditor::showSelection() {
    if (!outline_) return;
    outline_->hide();
    const auto id=selected().attribute("id").toStdString();
    if (!preview_ || interactive_->isChecked() || id.empty()) return;
    if (const auto bounds=preview_->ui.bounds(id)) {
        outline_->setRect(bounds->x,bounds->y,bounds->w,bounds->h);
        outline_->show();
    }
}

void UiEditor::rebuildTree() {
    QSignalBlocker blocker(tree_);
    tree_->clear();
    auto* root=new QTreeWidgetItem(tree_,{tr("Документ")});
    root->setFlags(root->flags() & ~Qt::ItemIsDragEnabled);
    auto* selection=root;
    const auto append=[&](auto& self,QTreeWidgetItem* parent,QDomElement element)->void {
        const auto path=nodePath(element);
        const auto identity=element.attribute("id");
        auto* row=new QTreeWidgetItem(parent,{identity.isEmpty()?element.tagName():element.tagName()+" #"+identity});
        row->setData(0,roleKey,path);
        row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
        row->setCheckState(1,enabled(element)?Qt::Checked:Qt::Unchecked);
        if (!enabled(element)) row->setForeground(0,tree_->palette().brush(QPalette::Disabled,QPalette::Text));
        const auto override=previewVisibility_.find(previewKeyFor(element));
        if (override!=previewVisibility_.end())
            row->setToolTip(0,*override?tr("Показан в предпросмотре"):tr("Скрыт в предпросмотре"));
        if (element.tagName()=="body") row->setFlags(row->flags() & ~Qt::ItemIsDragEnabled);
        if (path==selection_) selection=row;
        for (auto child=element.firstChildElement();!child.isNull();child=child.nextSiblingElement()) self(self,row,child);
    };
    const auto visual=markup_.documentElement().firstChildElement("body");
    if (!visual.isNull()) append(append,root,visual);
    tree_->expandAll();
    tree_->setCurrentItem(selection);
    selection_=selection->data(0,roleKey).toString();
}

void UiEditor::inspect() {
    while (fields_->rowCount()) fields_->removeRow(0);
    const auto element=selected();
    if (element.isNull()) return;
    state_->setEnabled(!interactive_->isChecked() && !element.attribute("id").isEmpty());
    showSelection();
    const auto input=[&](const QString& label,const QString& value,const QString& code,
                         const std::function<void(QDomElement&,const QString&)>& write,const QString& hint=QString{}){
        auto* editor=new QLineEdit(value,this);
        editor->setObjectName("ui.property."+code);
        editor->setPlaceholderText(hint);
        if (!hint.isEmpty()) editor->setToolTip(hint);
        fields_->addRow(label,editor);
        connect(editor,&QLineEdit::editingFinished,this,[this,editor,write,value,path=selection_]{
            if (!valid_ || editor->text()==value) return;
            auto node=elementAt(markup_,path);
            if (node.isNull()) return;
            write(node,editor->text());
            commit();
        });
    };
    const auto attribute=[&](const QString& label,const QString& key) {
        input(label,element.attribute(key),key,[key](QDomElement& part,const QString& value){ setXmlAttribute(part,key,value); });
    };

    if (element.tagName()=="rml") {
        attribute(tr("Роль"),"role");
        attribute(tr("Порядок отрисовки"),"order");
        attribute(tr("Начальный фокус"),"focus");
        attribute(tr("Режим ввода"),"input");
        const auto head=element.firstChildElement("head");
        for (auto link=head.firstChildElement("link");!link.isNull();link=link.nextSiblingElement("link")) {
            const auto type=link.attribute("type");
            if (type!="text/rcss" && type!="text/template") continue;
            const auto href=link.attribute("href");
            auto* open=new QPushButton(href,this);
            connect(open,&QPushButton::clicked,this,[this,href]{ openStyleSheet(href); });
            fields_->addRow(type=="text/rcss"?tr("Стиль"):tr("Шаблон"),open);
        }
        const auto linkAsset=[](QDomElement& root,const QString& value,const QString& type){
            if (value.isEmpty()) return;
            auto markup=root.ownerDocument();
            auto head=root.firstChildElement("head");
            if (head.isNull()) {
                head=markup.createElement("head");
                root.insertBefore(head,root.firstChild());
            }
            auto link=markup.createElement("link");
            link.setAttribute("type",type);
            link.setAttribute("href",value);
            head.appendChild(link);
        };
        input(tr("Подключить стиль"),{},"stylesheet",[linkAsset](QDomElement& document,const QString& file){
            linkAsset(document,file,"text/rcss");
        },"style.rcss");
        input(tr("Подключить шаблон"),{},"template",[linkAsset](QDomElement& document,const QString& file){
            linkAsset(document,file,"text/template");
        },"panel.rml");
        return;
    }

    const auto tag=element.tagName();
    const auto id=element.attribute("id");
    attribute(tr("ID"),"id");
    attribute(tr("Классы"),"class");
    attribute(tr("Условие показа"),"data-if");
    attribute(tr("Язык текста"),"lang");
    attribute(tr("Направление текста"),"dir");
    if (tag=="body" || tag=="p" || tag=="span" || tag=="label" || tag=="button" || tag=="input" || tag=="div") {
        auto* fonts=new QPushButton(tr("Выбрать шрифт проекта…"),this);
        fonts->setObjectName("uiSelectFont");
        connect(fonts,&QPushButton::clicked,this,[this,path=selection_]{ selectProjectFont(path); });
        fields_->addRow(fonts);
    }
    if (tag=="p" || tag=="span" || tag=="label" || tag=="button") {
        if (element.firstChildElement().isNull()) {
            input(tr("Текст"),element.text(),"text",[](QDomElement& part,const QString& value){
                while (!part.firstChild().isNull()) part.removeChild(part.firstChild());
                part.appendChild(part.ownerDocument().createTextNode(value));
            });
        }
        attribute(tr("Ключ перевода"),"data-loc");
    }
    if (tag=="img") {
        attribute(tr("Изображение"),"src");
        attribute(tr("Привязка изображения"),"data-attr-src");
    }
    if (tag=="button") {
        attribute(tr("Доступное имя"),"aria-label");
        attribute(tr("Действие"),"data-action");
    }
    if (tag=="progress") {
        attribute(tr("Значение"),"value");
        attribute(tr("Максимум"),"max");
        attribute(tr("Привязка значения"),"data-attr-value");
    }
    if (tag=="template") attribute(tr("Шаблон"),"src");

    if (preview_ && !id.isEmpty()) {
        if (const auto bounds=preview_->ui.bounds(id.toStdString()))
            fields_->addRow(tr("Размер в предпросмотре"),
                new QLabel(QString("%1 × %2 px").arg(bounds->w,0,'f',0).arg(bounds->h,0,'f',0),this));
    }
    const auto styles={
        std::pair{"Раскладка","display"},std::pair{"Направление","flex-direction"},std::pair{"Перенос элементов","flex-wrap"},
        std::pair{"Интервал","gap"},std::pair{"Вдоль оси","justify-content"},std::pair{"Поперёк оси","align-items"},
        std::pair{"Ширина","width"},std::pair{"Высота","height"},std::pair{"Мин. ширина","min-width"},std::pair{"Макс. ширина","max-width"},
        std::pair{"Мин. высота","min-height"},std::pair{"Макс. высота","max-height"},
        std::pair{"Внешние отступы","margin"},std::pair{"Внутренние отступы","padding"},
        std::pair{"Переполнение X","overflow-x"},std::pair{"Переполнение Y","overflow-y"},std::pair{"Позиция","position"},
        std::pair{"Цвет текста","color"},std::pair{"Фон","background-color"},std::pair{"Изображение и масштабирование","decorator"},
        std::pair{"Цвет изображения","image-color"},std::pair{"Рамка","border"},
        std::pair{"Скругление","border-radius"},std::pair{"Шрифт","font-family"},std::pair{"Размер текста","font-size"},
        std::pair{"Начертание","font-style"},std::pair{"Насыщенность","font-weight"},
        std::pair{"Межстрочный интервал","line-height"},std::pair{"Межбуквенный интервал","letter-spacing"},
        std::pair{"Выравнивание текста","text-align"},std::pair{"Перенос текста","white-space"},std::pair{"Прозрачность","opacity"}
    };
    for (const auto& [label,name] : styles) {
        const auto local=styleValue(element,name);
        auto computed=QString{};
        if (preview_ && !id.isEmpty()) {
            if (const auto property=preview_->ui.property(id.toStdString(),name))
                computed=property->inlineStyle?tr("Локально: %1").arg(string(property->value)):
                    property->file.empty()?tr("Вычислено: %1").arg(string(property->value)):
                    tr("%1 · %2 (%3:%4)").arg(string(property->value),string(property->selector),
                        QString::fromStdU16String(fs::path(property->file).filename().u16string())).arg(property->line);
        }
        input(tr(label),local,QString::fromLatin1(name),[name](QDomElement& part,const QString& value){ setInlineStyle(part,name,value); },computed);
    }
}

QDomElement UiEditor::selected() const { return elementAt(markup_,selection_); }

void UiEditor::commit() {
    if (!valid_) return;
    const auto text=markup_.toString(2);
    try {
        uiDocument(path_,text.toStdString());
    } catch (const std::exception& error) {
        showError(QString::fromUtf8(error.what()));
        const auto original=source_->toPlainText();
        markup_.setContent(original,QDomDocument::ParseOption::PreserveSpacingOnlyNodes);
        return;
    }
    QTextCursor cursor(source_->document());
    cursor.beginEditBlock();
    cursor.select(QTextCursor::Document);
    cursor.insertText(text);
    cursor.endEditBlock();
    rebuildTree();
    refresh();
}

void UiEditor::addElement(const QString& kind) {
    if (!valid_) return;
    auto parent=selected();
    if (parent.tagName()=="rml") parent=parent.firstChildElement("body");
    else if (parent.tagName()!="div" && parent.tagName()!="body") parent=parent.parentNode().toElement();
    if (parent.isNull()) return;
    const auto tag=kind=="Label"?"p":kind=="Image"?"img":kind=="Button"?"button":
        kind=="Progress Bar"?"progress":kind=="Template"?"template":"div";
    auto element=markup_.createElement(tag);
    const auto prefix=kind.toLower().replace(' ','-');
    QString id;
    const auto all=markup_.elementsByTagName("*");
    for (int number=1;;++number) {
        id=prefix+QString::number(number);
        bool duplicate=false;
        for (int i=0;i<all.size();++i) if (all.at(i).toElement().attribute("id")==id) { duplicate=true; break; }
        if (!duplicate) break;
    }
    element.setAttribute("id",id);
    if (kind=="Container") element.setAttribute("style","display: flex; flex-direction: column; min-height: 24dp;");
    if (kind=="Scroll View") element.setAttribute("style","overflow-y: auto; max-height: 200dp; min-height: 24dp;");
    if (kind=="Label" || kind=="Button") element.appendChild(markup_.createTextNode(tr("Текст")));
    if (kind=="Progress Bar") {
        element.setAttribute("value","50");
        element.setAttribute("max","100");
    }
    parent.appendChild(element);
    selection_=nodePath(element);
    commit();
}

void UiEditor::moveElement(const QString& from,const QString& to,bool inside,bool after) {
    if (!valid_ || from.isEmpty() || to.isEmpty() || from==to || to.startsWith(from+'/')) return;
    auto item=elementAt(markup_,from);
    auto target=elementAt(markup_,to);
    if (item.isNull() || target.isNull() || item.tagName()=="body") return;
    if (target.tagName()=="body") inside=true;
    auto parent=inside?target:target.parentNode().toElement();
    if (parent.tagName()!="div" && parent.tagName()!="body") return;
    if (inside) parent.appendChild(item);
    else if (after) parent.insertAfter(item,target);
    else parent.insertBefore(item,target);
    selection_=nodePath(item);
    commit();
}

void UiEditor::selectProjectFont(const QString& elementPath) {
    if (!valid_) return;
    const auto file=QFileDialog::getOpenFileName(this,tr("Выбрать шрифт проекта"),
        QString::fromStdU16String((root_/"Assets").u16string()),tr("Шрифты (*.ttf *.otf)"),
        nullptr,QFileDialog::DontUseNativeDialog);
    if (file.isEmpty()) return;
    const fs::path chosen(file.toStdU16String());
    if (!containsPath(root_/"Assets",chosen)) { showError(tr("Выберите шрифт из папки Assets")); return; }
    try {
        auto node=elementAt(markup_,elementPath);
        if (node.isNull()) return;
        const auto data=readText(chosen);
        const auto digest=QCryptographicHash::hash(QByteArrayView(data.data(),qsizetype(data.size())),QCryptographicHash::Sha256);
        const auto family="ui-"+QString::fromLatin1(digest.toHex().first(16));
        const auto path=QString::fromStdU16String(chosen.lexically_relative(path_.parent_path()).generic_u16string());
        if (path.contains('"') || path.contains('\\') || path.contains('\n')) {
            showError(tr("Имя файла шрифта содержит символы, которые нельзя записать в RCSS"));
            return;
        }
        auto root=markup_.documentElement();
        auto head=root.firstChildElement("head");
        if (head.isNull()) {
            head=markup_.createElement("head");
            root.insertBefore(head,root.firstChild());
        }
        bool declared=false;
        for (auto style=head.firstChildElement("style");!style.isNull();style=style.nextSiblingElement("style"))
            declared=declared || style.attribute("data-cn-font")==family;
        if (!declared) {
            auto style=markup_.createElement("style");
            style.setAttribute("data-cn-font",family);
            style.appendChild(markup_.createTextNode("@font-face { font-family: "+family+"; src: \""+path+"\"; }"));
            head.appendChild(style);
        }
        setInlineStyle(node,"font-family",family);
        selection_=nodePath(node);
        commit();
    } catch (const std::exception& error) { showError(QString::fromUtf8(error.what())); }
}

void UiEditor::openStyleSheet(const QString& location) {
    const auto relative=fs::path(location.toStdU16String());
    const auto file=(path_.parent_path()/relative).lexically_normal();
    if (openStyle && containsPath(root_,file) && (file.extension()==".rcss" || file.extension()==".rml") &&
        fs::is_regular_file(file))
        openStyle(file);
    else showError(tr("Связанный файл не найден в проекте"));
}

}
