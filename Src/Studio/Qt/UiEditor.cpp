#include "Studio/Qt/UiEditor.hpp"
#include "Studio/Qt/StudioTranslator.hpp"
#include "Studio/Qt/GizmoIcon.hpp"
#include "Studio/Qt/InspectorControls.hpp"
#include "Studio/Qt/TreeNameEditor.hpp"

#include "Core/Gameplay.hpp"
#include "UI/LegacyUi.hpp"
#include "World/Map2D.hpp"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFrame>
#include <QDropEvent>
#include <QFormLayout>
#include <QGraphicsPixmapItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QSplitter>
#include <QTabWidget>
#include <QTextBlock>
#include <QTreeWidget>
#include <QWheelEvent>
#include <QVBoxLayout>

#include <cmath>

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

template<class Visitor>
void visitElements(const QDomElement& element,const Visitor& visit) {
    if (element.isNull()) return;
    visit(element);
    for (auto child=element.firstChildElement();!child.isNull();child=child.nextSiblingElement())
        visitElements(child,visit);
}

bool interactiveTag(const QString& tag) {
    return tag=="button" || tag=="input" || tag=="select" || tag=="textarea";
}

bool acceptsChild(const QDomElement& parent,bool interactive) {
    const auto tag=parent.tagName();
    if (tag!="body" && tag!="div" && tag!="button" && tag!="template") return false;
    for (auto node=parent;interactive && !node.isNull();node=node.parentNode().toElement())
        if (node.tagName()=="button") return false;
    return true;
}

const InterfaceElement* legacyElement(const QDomElement& node,const std::vector<InterfaceElement>& layout) {
    auto item=layout.begin();
    const InterfaceElement* result=nullptr;
    visitElements(node.ownerDocument().documentElement(),[&](const QDomElement& element){
        if (item==layout.end() || element.tagName()!=string(item->tag)) return;
        if (element==node) result=&*item;
        ++item;
    });
    return result;
}

QPointF legacyPosition(const QDomElement& node,const std::vector<InterfaceElement>& layout,bool content=false) {
    for (auto current=node;!current.isNull();current=current.parentNode().toElement()) {
        if (const auto* item=legacyElement(current,layout)) {
            QPointF result(item->bounds[0],item->bounds[1]);
            if (content) result+=QPointF(item->padding[3],item->padding[0]);
            return result;
        }
    }
    return {};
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

void setXmlAttribute(QDomElement& element,const QString& name,const QString& value);

QString declarationValue(const QString& style,const QString& name) {
    const auto items=declarations(style);
    for (auto iter=items.crbegin();iter!=items.crend();++iter)
        if (iter->section(':',0,0).trimmed()==name) return iter->section(':',1).trimmed();
    return {};
}

QString changeDeclaration(const QString& style,const QString& name,const QString& value) {
    auto items=declarations(style);
    items.removeIf([&](const auto& item){ return item.section(':',0,0).trimmed()==name; });
    if (!value.isEmpty()) items.append(name+": "+value);
    return items.isEmpty()?QString{}:items.join("; ")+';';
}

QString styleValue(const QDomElement& element,const QString& name) {
    return declarationValue(element.attribute("style"),name);
}

void setInlineStyle(QDomElement& element,const QString& name,const QString& value) {
    setXmlAttribute(element,"style",changeDeclaration(element.attribute("style"),name,value));
}

void linkUiAsset(QDomElement root,const QString& value,const QString& type) {
    if (value.isEmpty()) return;
    auto markup=root.ownerDocument();
    auto head=root.firstChildElement("head");
    if (head.isNull()) {
        head=markup.createElement("head");
        root.insertBefore(head,root.firstChild());
    }
    for (auto link=head.firstChildElement("link");!link.isNull();link=link.nextSiblingElement("link"))
        if (link.attribute("href")==value && link.attribute("type")==type) return;
    auto link=markup.createElement("link");
    link.setAttribute("type",type);
    link.setAttribute("href",value);
    head.appendChild(link);
}

class LayoutTree final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
    std::function<void(const QString&,const QString&,bool,bool)> move;
    std::function<void()> remove;
protected:
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key()==Qt::Key_Delete || event->key()==Qt::Key_Backspace) { if (remove) remove(); return; }
        QTreeWidget::keyPressEvent(event);
    }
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
    QIcon ownerGizmo;

protected:
    void drawForeground(QPainter* painter,const QRectF& rect) override {
        QGraphicsView::drawForeground(painter,rect);
        if (ownerGizmo.isNull() || interactive) return;
        const auto position=painter->worldTransform().map(sceneRect().topLeft()).toPoint()+QPoint(5,5);
        painter->save();
        painter->resetTransform();
        ownerGizmo.paint(painter,QRect(position,QSize(20,20)));
        painter->restore();
    }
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

using Slices=std::array<int,4>;

Slices pixelValues(const QString& value) {
    Slices result{};
    const auto parts=value.simplified().split(' ');
    for (int i=0;i<4;++i) result[i]=std::clamp(parts.value(i).toInt(),0,16384);
    return result;
}

QString pixelText(const Slices& values) {
    QStringList parts;
    for (const auto value:values) parts.append(QString::number(value));
    return parts.join(' ');
}

bool validSlices(const QSize& image,const Slices& values) {
    return values[1]+values[3]<image.width() && values[0]+values[2]<image.height();
}

class SliceGuides final : public QWidget {
public:
    SliceGuides(QImage image,Slices values,QWidget* parent)
        :QWidget(parent),image_(std::move(image)),values_(values) {
        setMinimumSize(260,240);
        setObjectName("ui.nineSlice.guides");
    }
    std::function<void(int,int)> moved;

    void setSlices(const Slices& values) { values_=values; update(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter paint(this);
        const auto box=imageBox();
        paint.setClipRect(box);
        for (int y=0;y<box.height();y+=10)
            for (int x=0;x<box.width();x+=10)
                paint.fillRect(QRectF(box.left()+x,box.top()+y,10,10),
                               (x/10+y/10)%2?QColor(72,77,85):QColor(45,50,59));
        paint.drawImage(box,image_);
        paint.setPen(QPen(validSlices(image_.size(),values_)?QColor(100,224,255):QColor(255,117,105),2));
        const auto edges=positions(box);
        paint.drawLine(QPointF(box.left(),edges[0]),QPointF(box.right(),edges[0]));
        paint.drawLine(QPointF(edges[1],box.top()),QPointF(edges[1],box.bottom()));
        paint.drawLine(QPointF(box.left(),edges[2]),QPointF(box.right(),edges[2]));
        paint.drawLine(QPointF(edges[3],box.top()),QPointF(edges[3],box.bottom()));
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button()!=Qt::LeftButton || !imageBox().adjusted(-8,-8,8,8).contains(event->position())) return;
        const auto edges=positions(imageBox());
        double closest=9;
        for (int i=0;i<4;++i) {
            const auto coordinate=i%2?event->position().x():event->position().y();
            if (const auto distance=std::abs(coordinate-edges[i]);distance<closest) {
                closest=distance;
                active_=i;
            }
        }
        if (active_>=0) setCursor(active_%2?Qt::SplitHCursor:Qt::SplitVCursor);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (active_<0 || !moved) return;
        const auto box=imageBox();
        const auto point=event->position()-box.topLeft();
        const auto ratio=active_%2?point.x()/box.width():point.y()/box.height();
        const int extent=active_%2?image_.width():image_.height();
        const auto fromStart=std::clamp(qRound(ratio*extent),0,extent-1);
        const auto requested=active_==1 || active_==2?extent-fromStart:fromStart;
        moved(active_,std::clamp(requested,0,std::max(0,extent-1-values_[(active_+2)%4])));
    }

    void mouseReleaseEvent(QMouseEvent*) override { active_=-1; unsetCursor(); }

private:
    QRectF imageBox() const {
        const auto size=image_.size().scaled(this->size()-QSize(20,20),Qt::KeepAspectRatio);
        return {(width()-size.width())*.5,(height()-size.height())*.5,qreal(size.width()),qreal(size.height())};
    }

    std::array<qreal,4> positions(const QRectF& box) const {
        const auto x=box.width()/image_.width(),y=box.height()/image_.height();
        return {box.top()+values_[0]*y,box.right()-values_[1]*x,
                box.bottom()-values_[2]*y,box.left()+values_[3]*x};
    }

    QImage image_;
    Slices values_;
    int active_=-1;
};
}

struct UiEditor::Preview {
    std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> target;
    std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> renderer;
    ResponsiveUi ui;
    std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> background{nullptr,SDL_DestroyTexture};
    struct LegacyElement {
        InterfaceElement element;
        QString path;
    };
    std::vector<LegacyElement> elements;

    Preview(QSize resolution,const fs::path& root,const fs::path& font)
        :target(SDL_CreateSurface(resolution.width(),resolution.height(),SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface),
         renderer(target?SDL_CreateSoftwareRenderer(target.get()):nullptr,SDL_DestroyRenderer),
         ui(check(renderer.get()),root,font) {}

    static SDL_Renderer* check(SDL_Renderer* value) {
        if (!value) throw std::runtime_error(SDL_GetError());
        return value;
    }
};

UiEditor::UiEditor(const fs::path& file,const Project& project,const fs::path& font,QPlainTextEdit* source,QWidget* parent,bool docked)
    :QWidget(parent),path_(file),root_(project.root()),font_(font),
     gameVariables_(variableDefaults(project.data)),
     language_(project.language()),projectName_(project.name()),source_(source),tree_(docked?nullptr:new LayoutTree(this)),
     fields_(new QFormLayout),scene_(new QGraphicsScene(this)),view_(new PreviewView(scene_,this)),
     size_(new QComboBox(this)),state_(new QComboBox(this)),interactive_(new QCheckBox(tr("Проверка ввода"),this)),status_(new QLabel(this)) {
    legacy_=path_.extension()==".rml";
    if (!legacy_) {
        try { legacy_=uiDocument(path_,source_->toPlainText().toStdString()).version==1; }
        catch (const std::exception&) {}
    }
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
    if (tree_) {
        auto* hierarchy=new QWidget(split);
        auto* hierarchyLayout=new QVBoxLayout(hierarchy);
        hierarchyLayout->setContentsMargins(0,0,0,0);
        auto* add=new QPushButton(tr("Добавить элемент"),hierarchy);
        add->setObjectName("uiAddElement");
        auto* menu=new QMenu(add);
        populateAddMenu(*menu);
        add->setMenu(menu);
        hierarchyLayout->addWidget(add);
        tree_->setObjectName("uiElementTree");
        tree_->setHeaderLabel(tr("Элемент"));
        tree_->setColumnWidth(0,120);
        tree_->setDragDropMode(QAbstractItemView::InternalMove);
        hierarchyLayout->addWidget(tree_);
        static_cast<LayoutTree*>(tree_)->move=[this](const QString& from,const QString& to,bool inside,bool after){
            moveElement(from,to,inside,after);
        };
        static_cast<LayoutTree*>(tree_)->remove=[this]{ removeElement(); };
        nameEditor_=new TreeNameEditor(tree_,[this](const QModelIndex& index,const QString& name){
            const auto path=index.data(roleKey).toString();
            QTimer::singleShot(0,this,[this,path,name]{ renameElement(path,name); });
        });
        tree_->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(tree_,&QTreeWidget::customContextMenuRequested,this,[this](const QPoint& point){
            auto* item=tree_->itemAt(point);
            if (!item) return;
            tree_->setCurrentItem(item);
            auto* actions=new QMenu(tree_);
            actions->setAttribute(Qt::WA_DeleteOnClose);
            nameEditor_->addAction(*actions,item);
            populateElementMenu(*actions);
            actions->popup(tree_->viewport()->mapToGlobal(point));
        });
        split->addWidget(hierarchy);
    }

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
    size_->setVisible(!legacy_);
    state_->setObjectName("uiPreviewState");
    state_->addItem(tr("Обычное"),QString{});
    state_->addItem(tr("Наведение"),"hover");
    state_->addItem(tr("Фокус"),"focus");
    state_->addItem(tr("Нажатие"),"active");
    state_->addItem(tr("Выбран"),"selected");
    state_->addItem(tr("Недоступен"),"disabled");
    state_->setToolTip(tr("Состояние выделенного элемента в предпросмотре"));
    viewportTools->addWidget(state_);
    state_->setVisible(!legacy_);
    auto* options=new QPushButton(tr("Холст…"),canvas);
    options->setVisible(!legacy_);
    options->setObjectName("uiCanvasSettings");
    viewportTools->addWidget(options);
    auto* sizes=new QPushButton(tr("Проверить размеры…"),canvas);
    sizes->setVisible(!legacy_);
    sizes->setObjectName("uiCanvasReviewSizes");
    connect(sizes,&QPushButton::clicked,this,[this]{ reviewCanvasSizes(); });
    viewportTools->addWidget(sizes);
    viewportTools->addStretch();
    canvasLayout->addLayout(viewportTools);
    interactive_->setObjectName("uiInteractivePreview");
    interactive_->setToolTip(tr("Проверять кнопки и прокрутку на холсте"));
    canvasLayout->addWidget(interactive_,0,Qt::AlignLeft);
    interactive_->setVisible(!legacy_);
    connect(options,&QPushButton::clicked,this,[this]{ canvasSettings(); });
    view_->setObjectName("uiPreview");
    view_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view_->setMouseTracking(true);
    view_->viewport()->setMouseTracking(true);
    canvasLayout->addWidget(view_,1);
    split->addWidget(canvas);

    auto* inspector=new QScrollArea(this);
    inspectorPanel_=inspector;
    inspector->setObjectName("uiElementInspector");
    inspector->setWidgetResizable(true);
    styleInspector(*inspector);
    auto* content=new QWidget(inspector);
    content->setLayout(fields_);
    fields_->setRowWrapPolicy(QFormLayout::WrapLongRows);
    inspector->setWidget(content);
    if (!docked) {
        split->addWidget(inspector);
        split->setStretchFactor(1,1);
        split->setSizes({146,550,200});
    }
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
    animation_.setInterval(33);
    connect(&animation_,&QTimer::timeout,this,[this]{
        if (legacy_ || !preview_ || !isVisible()) return;
        try { paintPreview(*preview_,false); }
        catch (const std::exception& error) { animation_.stop(); showError(studioDiagnostic(error.what())); }
    });
    connect(source_,&QPlainTextEdit::textChanged,this,[this]{ refresh(); });
    connect(size_,&QComboBox::currentIndexChanged,this,[this]{ saveCanvasSettings(); refresh(); });
    connect(interactive_,&QCheckBox::toggled,this,[this](bool on){
        auto* view=static_cast<PreviewView*>(view_);
        view->interactive=on;
        state_->setEnabled(!on && !selected().attribute("id").isEmpty());
        animation_.stop();
        update_.stop();
        reload();
        if (on) {
            view->setFocus();
            if (!legacy_) animation_.start();
        }
    });
    static_cast<PreviewView*>(view_)->input=[this](const SDL_Event& event,QPointF position,SDL_Keymod modifiers){
        previewInput(event,position,modifiers);
    };
    if (tree_) {
        connect(tree_,&QTreeWidget::currentItemChanged,this,[this](const QTreeWidgetItem* item){
            if (item) selectElement(item->data(0,roleKey).toString());
        });
    }
    connect(state_,&QComboBox::currentIndexChanged,this,[this]{ refresh(); });
    static_cast<PreviewView*>(view_)->select=[this](QPointF position){
        if (!preview_) return;
        if (legacy_) {
            for (auto item=preview_->elements.rbegin();item!=preview_->elements.rend();++item) {
                const auto& b=item->element.bounds;
                if (QRectF(b[0],b[1],b[2],b[3]).contains(position)) { selectPath(item->path); return; }
            }
        } else if (const auto id=preview_->ui.hitId({float(position.x()),float(position.y())},true)) {
            const auto identity=string(*id);
            visitElements(markup_.documentElement().firstChildElement("body"),[&](const QDomElement& element){
                if (element.attribute("id")==identity) selectPath(nodePath(element));
            });
        }
    };
    refresh();
}

UiEditor::~UiEditor() { delete inspectorPanel_.data(); }
void UiEditor::refresh() { update_.start(); }

void UiEditor::setOwnerGizmo(std::string_view icon) {
    static_cast<PreviewView*>(view_)->ownerGizmo=gizmoIcon(icon);
    view_->viewport()->update();
}

void UiEditor::setNovelPreview(std::optional<UiState> novel) {
    novelPreview_=std::move(novel);
    refresh();
}

void UiEditor::attachInspector(QStackedWidget& inspector) { inspector.addWidget(inspectorPanel_); }
void UiEditor::showInspector(QStackedWidget& inspector) { inspector.setCurrentWidget(inspectorPanel_); }

void UiEditor::populateAddMenu(QMenu& menu,const std::function<void()>& selectParent) {
    for (const auto& kind : legacy_?QStringList{"Container","Label","Image","Button"}:
            QStringList{"Container","Label","Image","Button","Progress Bar","Grid","Repeated List","Scroll View","Template"})
        menu.addAction(tr(kind.toLatin1().constData()),this,[this,kind,selectParent]{
            if (selectParent) selectParent();
            addElement(kind);
        });
}

void UiEditor::populateElementMenu(QMenu& actions) {
    const auto part=selected();
    if (!legacy_ && part.tagName()!="rml") {
        const auto key=previewKeyFor(part);
        auto* show=actions.addAction(tr("Показать в предпросмотре"),this,[this,key]{ previewVisibility_[key]=true; rebuildTree(); refresh(); });
        auto* hide=actions.addAction(tr("Скрыть в предпросмотре"),this,[this,key]{ previewVisibility_[key]=false; rebuildTree(); refresh(); });
        auto* clear=actions.addAction(tr("Видимость по документу"),this,[this,key]{ previewVisibility_.remove(key); rebuildTree(); refresh(); });
        show->setObjectName("uiPreviewShow");
        hide->setObjectName("uiPreviewHide");
        clear->setObjectName("uiPreviewReset");
        clear->setEnabled(previewVisibility_.contains(key));
        actions.addSeparator();
    }
    auto* remove=actions.addAction(tr("Удалить элемент"),this,[this]{ removeElement(); });
    remove->setEnabled(!part.isNull() && part.tagName()!="rml" && part.tagName()!="body");
}

void UiEditor::selectElement(const QString& path) {
    selection_=path;
    QTimer::singleShot(0,this,[this]{ inspect(); });
    if (state_->currentIndex()) refresh();
}

void UiEditor::renameElement(const QString& path,const QString& name) {
    if (path.isEmpty() || name.trimmed().isEmpty()) return;
    editComponent(path,[&](QDomElement& element){
        if (element.tagName()!="rml" && element.tagName()!="body")
            element.setAttribute("data-cn-editor-name",name.trimmed());
    });
}

void UiEditor::setElementEnabled(const QString& path,bool active) {
    if (legacy_ || path.isEmpty()) return;
    // Rebuild the inspector after the checkbox signal has returned.
    QTimer::singleShot(0,this,[this,path,active]{
        if (!syncDocument()) return;
        auto element=elementAt(markup_,path);
        if (element.isNull() || active==enabled(element)) return;
        if (active) element.removeAttribute("data-cn-enabled");
        else element.setAttribute("data-cn-enabled","false");
        selection_=path;
        commit();
    });
}

void UiEditor::setScenePreview(QSize resolution,std::function<void(SDL_Renderer*,QSize)> background,Json variables,
                               std::optional<UiState> novel) {
    sceneResolution_=resolution;
    sceneBackground_=std::move(background);
    sceneVariables_=std::move(variables);
    novelPreview_=std::move(novel);
    if (!legacy_ && resolution.isValid()) {
        const QSignalBlocker blocker(size_);
        size_->insertItem(0,tr("Размер сцены (%1 × %2)").arg(resolution.width()).arg(resolution.height()),resolution);
        size_->setCurrentIndex(0);
    }
    refresh();
}

void UiEditor::selectPath(const QString& path) {
    if (canvasSelection) { canvasSelection(path); return; }
    if (!tree_) return;
    for (QTreeWidgetItemIterator iter(tree_);*iter;++iter) {
        if ((*iter)->data(0,roleKey).toString()!=path) continue;
        tree_->setCurrentItem(*iter);
        tree_->scrollToItem(*iter);
        return;
    }
}

void UiEditor::removeElement() {
    if (!syncDocument()) return;
    const auto part=selected();
    if (part.isNull() || part.tagName()=="rml" || part.tagName()=="body") return;
    auto parent=part.parentNode();
    parent.removeChild(part);
    selection_=nodePath(parent.toElement());
    commit();
}

bool UiEditor::syncDocument() {
    const auto source=source_->toPlainText();
    if (source==documentSource_) return valid_;
    documentSource_=source;
    try {
        if (legacy_) interfaceElements(source.toStdString(),path_);
        else if (uiDocument(path_,source.toStdString()).version!=2)
            throw std::runtime_error("Visual layout requires UI version 2");
        QDomDocument parsed;
        const auto result=parsed.setContent(source,QDomDocument::ParseOption::PreserveSpacingOnlyNodes);
        if (!result) throw std::runtime_error(result.errorMessage.toStdString());
        if (parsed.documentElement().tagName()!="rml" || parsed.documentElement().firstChildElement("body").isNull())
            throw std::runtime_error("UI document requires <rml> and <body>");
        valid_=true;
        if (parsed.toString()!=markup_.toString()) {
            markup_=parsed;
            rebuildTree();
        }
        return true;
    } catch (const std::exception& error) {
        valid_=false;
        showError(studioDiagnostic(error.what()));
        return false;
    }
}

void UiEditor::reload() {
    if (!syncDocument()) return;
    try {
        render();
        showError({});
    } catch (const std::exception& error) {
        showError(studioDiagnostic(error.what()));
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

void UiEditor::render(QStringList* diagnostics) {
    if (legacy_) {
        const auto resolution=sceneResolution_.isValid()?sceneResolution_:QSize(480,270);
        auto next=std::make_unique<Preview>(resolution,root_,font_);
        auto elements=interfaceElements(source_->toPlainText().toStdString(),path_);
        auto element=elements.begin();
        visitElements(markup_.documentElement(),[&](const QDomElement& node){
            if (element!=elements.end() && node.tagName()==string(element->tag))
                next->elements.push_back({std::move(*element++),nodePath(node)});
        });
        paintPreview(*next,true,diagnostics);
        preview_=std::move(next);
        return;
    }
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
    UiState sample=novelPreview_.value_or(UiState{});
    sample.lives=3;
    sample.orbs=12;
    sample.hasLives=true;
    sample.hasOrbs=true;
    const auto translate=[this](const std::string& text){ return translations_.value(text,text); };
    if (doc.role==UiRole::Rpg) {
        const auto& variables=previewRpgVariables_?*previewRpgVariables_:gameVariables_;
        if (previewRpgVariables_ || variables.contains("ui_rows") || variables.contains("orbs") || variables.contains("lives") || variables.contains("stars"))
            applyRpgUiVariables(sample,variables,Json::object(),translate("Encounter"));
    }
    next->ui.setLanguage(language_);
    next->ui.setTranslations(translate);
    sample.title=projectName_;
    if (!novelPreview_) {
        sample.speaker=tr("Имя персонажа").toStdString();
        sample.text=tr("Пример реплики. Текст переносится, когда ширина окна меняется.").toStdString();
        sample.canContinue=true;
    }
    sample.canResume=true;
    if (sample.rows.empty())
        for (int i=1;i<=6;++i) {
            const auto title=tr("Элемент %1").arg(i).toStdString();
            sample.rows.push_back({"row-"+std::to_string(i),title,{},{},{},i==1,false});
        }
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
    next->ui.setVariables(gameVariables_,sceneVariables_);
    next->ui.open("document",doc);
    if (!interactive_->isChecked())
        next->ui.setPreviewState(selected().attribute("id").toStdString(),state_->currentData().toString().toStdString(),true);
    paintPreview(*next,true,diagnostics);
    preview_=std::move(next);
}

void UiEditor::paintPreview(Preview& preview,bool replace,QStringList* messages) {
    auto* renderer=preview.renderer.get();
    SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
    const auto color=sceneBackground_ && backgroundImage_.isEmpty()?QColor(32,25,32):background_;
    SDL_SetRenderDrawColor(renderer,color.red(),color.green(),color.blue(),255);
    SDL_RenderClear(renderer);
    const auto& pixels=*preview.target;
    if (sceneBackground_ && (!preview.background || legacy_)) sceneBackground_(renderer,{pixels.w,pixels.h});
    if (preview.background) {
        float width=0.f,height=0.f;
        SDL_GetTextureSize(preview.background.get(),&width,&height);
        if (width>0.f && height>0.f) {
            const auto scale=std::min(pixels.w/width,pixels.h/height);
            const SDL_FRect box{(pixels.w-width*scale)/2.f,(pixels.h-height*scale)/2.f,width*scale,height*scale};
            SDL_RenderTexture(renderer,preview.background.get(),nullptr,&box);
        }
    }
    if (legacy_) drawLegacy(preview);
    else {
        const auto preset=size_->currentData().toSize();
        const int hiDpiIndex=sceneResolution_.isValid()?4:3;
        const auto density=size_->currentIndex()==hiDpiIndex?2.f:(preset.isValid()?1.f:customDensity_);
        preview.ui.render(pixels.w,pixels.h,density);
    }
    SDL_RenderPresent(renderer);
    const auto diagnostics=preview.ui.takeDiagnostics();
    if (messages) {
        for (const auto& issue:diagnostics) messages->push_back(studioDiagnostic(issue.c_str()));
    } else if (!diagnostics.empty()) throw std::runtime_error(diagnostics.front());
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

void UiEditor::drawLegacy(Preview& preview) {
    struct FontSession {
        FontSession() { if (!TTF_Init()) throw std::runtime_error(SDL_GetError()); }
        ~FontSession() { TTF_Quit(); }
    } fontSession;
    auto fontPath=root_/"Assets/Fonts/Montserrat-Regular.ttf";
    if (!fs::is_regular_file(fontPath)) fontPath=font_.parent_path()/"Montserrat-Regular.ttf";
    if (!fs::is_regular_file(fontPath)) fontPath=bundledUiFonts()/"NotoSans.ttf";
    const std::unique_ptr<TTF_Font,decltype(&TTF_CloseFont)> font(TTF_OpenFont(fontPath.string().c_str(),13),TTF_CloseFont);
    const std::unique_ptr<TTF_Font,decltype(&TTF_CloseFont)> heading(TTF_OpenFont(fontPath.string().c_str(),28),TTF_CloseFont);
    if (!font || !heading) throw std::runtime_error(SDL_GetError());
    MapRenderer images;
    for (const auto& item : preview.elements) {
        const auto& element=item.element;
        const auto& b=element.bounds;
        if (!std::ranges::all_of(b,[](float n){ return std::isfinite(n) && std::abs(n)<=100000.f; })) continue;
        const SDL_FRect bounds{b[0],b[1],b[2],b[3]};
        if (element.tag=="img") {
            if (!element.text.empty()) {
                const auto path=Project{root_/"project.cnproj",{}}.asset(element.text);
                SDL_RenderTexture(preview.renderer.get(),images.image(preview.renderer.get(),path),nullptr,&bounds);
            }
            continue;
        }
        std::optional<SDL_Color> color;
        if (element.background) {
            const auto& rgba=*element.background;
            color=SDL_Color{rgba[0],rgba[1],rgba[2],rgba[3]};
        }
        auto text=element.text;
        if (element.id=="game-title") text=projectName_;
        const auto key=element.localizationKey.empty() && element.id=="new-game"?"new_game":element.localizationKey;
        if (!key.empty() && !text.empty()) text=translations_.value(key,text);
        drawLegacyUiElement(preview.renderer.get(),element.tag,bounds,color,translations_.value(text,text),
                            font.get(),heading.get(),element.alignment);
    }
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
    } catch (const std::exception& error) { showError(studioDiagnostic(error.what())); }
}

void UiEditor::reviewCanvasSizes() {
    if (!syncDocument()) return;
    QDialog dialog(this);
    dialog.setObjectName("uiCanvasSizeReview");
    dialog.setWindowTitle(tr("Проверка размеров интерфейса"));
    auto* layout=new QVBoxLayout(&dialog);
    const auto displayedState=interactive_->isChecked()?tr("Проверка ввода"):state_->currentText();
    layout->addWidget(new QLabel(tr("Локаль: %1 · Состояние: %2").arg(string(language_),displayedState),&dialog));
    auto* grid=new QGridLayout;
    layout->addLayout(grid);
    const QSignalBlocker blockSize(size_);
    const auto original=size_->currentIndex();
    const std::array<QSize,4> presets{{{960,540},{640,480},{390,640},{1920,1080}}};
    for (int i=0;i<4;++i) {
        auto* panel=new QVBoxLayout;
        grid->addLayout(panel,i/2,i%2);
        const auto label=i==3?QStringLiteral("960 × 540 @2x"):
            QString("%1 × %2").arg(presets[i].width()).arg(presets[i].height());
        panel->addWidget(new QLabel(label,&dialog),0,Qt::AlignCenter);
        const int offset=sceneResolution_.isValid()?1:0;
        size_->setCurrentIndex(i+offset);
        try {
            QStringList messages;
            render(&messages);
            auto* image=new QLabel(&dialog);
            image->setProperty("presetFrame",true);
            image->setPixmap(pixmap_->pixmap().scaled(330,190,Qt::KeepAspectRatio,Qt::SmoothTransformation));
            image->setToolTip(messages.isEmpty()?label:messages.join('\n'));
            panel->addWidget(image,0,Qt::AlignCenter);
            if (!messages.isEmpty()) {
                auto* warning=new QLabel(tr("Замечаний: %1").arg(messages.size()),&dialog);
                warning->setToolTip(messages.join('\n'));
                panel->addWidget(warning,0,Qt::AlignCenter);
            }
            const auto selectedId=selected().attribute("id").toStdString();
            if (const auto bounds=selectedId.empty()?std::nullopt:preview_->ui.layout(selectedId)) {
                if (bounds->overflow.x>.5f || bounds->overflow.y>.5f)
                    panel->addWidget(new QLabel(tr("Переполнение элемента: %1 × %2 px")
                        .arg(bounds->overflow.x,0,'f',0).arg(bounds->overflow.y,0,'f',0),&dialog));
            }
        } catch (const std::exception& error) {
            auto* message=new QLabel(studioDiagnostic(error.what()),&dialog);
            message->setTextFormat(Qt::PlainText);
            message->setWordWrap(true);
            panel->addWidget(message);
        }
    }
    size_->setCurrentIndex(original);
    reload();
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Close,&dialog);
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    dialog.exec();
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
    if (!preview_ || interactive_->isChecked()) return;
    if (legacy_) {
        for (const auto& item : preview_->elements) if (item.path==selection_) {
            const auto& b=item.element.bounds;
            outline_->setRect(b[0],b[1],b[2],b[3]);
            outline_->show();
            return;
        }
        return;
    }
    const auto id=selected().attribute("id").toStdString();
    if (id.empty()) return;
    if (const auto bounds=preview_->ui.bounds(id)) {
        outline_->setRect(bounds->x,bounds->y,bounds->w,bounds->h);
        outline_->show();
    }
}

void UiEditor::appendElement(QTreeWidgetItem& parent,const QDomElement& element,int pathRole) const {
    const auto identity=element.attribute("id");
    const auto type=element.tagName();
    const auto description=identity.isEmpty()?type:type+" #"+identity;
    const auto name=element.attribute("data-cn-editor-name");
    auto* row=new QTreeWidgetItem(&parent,{name.isEmpty()?description:name});
    row->setData(0,pathRole,nodePath(element));
    if (type!="body") setTreeEditName(*row,name.isEmpty()?description:name);
    if (!name.isEmpty()) row->setToolTip(0,description);
    if (!enabled(element)) row->setForeground(0,palette().brush(QPalette::Disabled,QPalette::Text));
    const auto override=previewVisibility_.find(previewKeyFor(element));
    if (override!=previewVisibility_.end())
        row->setToolTip(0,*override?tr("Показан в предпросмотре"):tr("Скрыт в предпросмотре"));
    if (element.tagName()=="body") row->setFlags(row->flags() & ~Qt::ItemIsDragEnabled);
    for (auto child=element.firstChildElement();!child.isNull();child=child.nextSiblingElement())
        appendElement(*row,child,pathRole);
    if (row->childCount()) row->setExpanded(true);
}

void UiEditor::appendCanvasElements(QTreeWidgetItem& root,int pathRole) const {
    const auto body=markup_.documentElement().firstChildElement("body");
    for (auto child=body.firstChildElement();!child.isNull();child=child.nextSiblingElement())
        appendElement(root,child,pathRole);
}

void UiEditor::rebuildTree() {
    if (!tree_) {
        if (hierarchyChanged) hierarchyChanged(selection_);
        return;
    }
    QSignalBlocker blocker(tree_);
    tree_->clear();
    auto* root=new QTreeWidgetItem(tree_,{QString::fromStdU16String(path_.filename().u16string())});
    root->setFlags(root->flags() & ~Qt::ItemIsDragEnabled);
    const auto visual=markup_.documentElement().firstChildElement("body");
    if (!visual.isNull()) appendElement(*root,visual,roleKey);
    tree_->expandAll();
    auto* selection=root;
    for (QTreeWidgetItemIterator it(tree_);*it;++it)
        if ((*it)->data(0,roleKey).toString()==selection_) { selection=*it; break; }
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
            if (editor->text()==value || !syncDocument()) return;
            auto node=elementAt(markup_,path);
            if (node.isNull()) return;
            write(node,editor->text());
            commit();
        });
    };
    const auto attribute=[&](const QString& label,const QString& key) {
        input(label,element.attribute(key),key,[key](QDomElement& part,const QString& value){ setXmlAttribute(part,key,value); });
    };

    if (element.tagName()!="rml" && element.tagName()!="body")
        attribute(tr("Название в иерархии"),"data-cn-editor-name");

    if (legacy_) {
        const auto tag=element.tagName();
        if (tag=="rml" || tag=="body") return;
        attribute(tr("ID"),"id");
        if ((tag=="p" || tag=="button" || tag=="h1") && element.firstChildElement().isNull()) {
            input(tr("Текст"),element.text(),"text",[](QDomElement& part,const QString& value){
                while (!part.firstChild().isNull()) part.removeChild(part.firstChild());
                part.appendChild(part.ownerDocument().createTextNode(value));
            });
        }
        const auto direction=flexDirection(element.parentNode().toElement());
        const bool relative=!direction.isEmpty() || element.attribute("space")=="parent";
        if (direction!="row") attribute(relative?tr("X от родителя"):tr("Позиция X"),"x");
        if (direction!="column") attribute(relative?tr("Y от родителя"):tr("Позиция Y"),"y");
        attribute(tr("Ширина"),"width");
        attribute(tr("Высота"),"height");
        if (tag=="img") attribute(tr("Изображение"),"src");
        else if (tag!="button") attribute(tr("Фон (#RRGGBBAA)"),"background");
        if (tag=="div" || tag=="button") attribute(tr("Внутренние отступы"),"padding");
        if (tag=="p" || tag=="h1") inspectComponents(element);
        if (tag=="p" || tag=="h1" || tag=="button") attribute(tr("Ключ перевода"),"data-loc");
        if (tag=="button") attribute(tr("Действие"),"onclick");
        inspectFlex(element);
        return;
    }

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
        auto* styleBrowse=new QPushButton(tr("Подключить файл стилей…"),this);
        connect(styleBrowse,&QPushButton::clicked,this,[this]{ chooseUiLink("text/rcss"); });
        fields_->addRow(styleBrowse);
        auto* templateBrowse=new QPushButton(tr("Подключить шаблон…"),this);
        connect(templateBrowse,&QPushButton::clicked,this,[this]{ chooseUiLink("text/template"); });
        fields_->addRow(templateBrowse);
        input(tr("Путь к стилям"),{},"stylesheet",[](QDomElement& document,const QString& file){
            linkUiAsset(document,file,"text/rcss");
        },"style.rcss");
        input(tr("Путь к шаблону"),{},"template",[](QDomElement& document,const QString& file){
            linkUiAsset(document,file,"text/template");
        },"panel.rml");
        return;
    }

    const auto tag=element.tagName();
    const auto id=element.attribute("id");
    auto* active=new QCheckBox(this);
    active->setObjectName("ui.property.enabled");
    active->setAccessibleName(tr("Активен"));
    active->setChecked(enabled(element));
    connect(active,&QCheckBox::clicked,active,[this,path=selection_](bool checked){ setElementEnabled(path,checked); });
    fields_->addRow(tr("Активен"),active);
    attribute(tr("ID"),"id");
    attribute(tr("Условие показа"),"data-if");
    attribute(tr("Язык текста"),"lang");
    attribute(tr("Направление текста"),"dir");
    if (tag=="body" || tag=="p" || tag=="h1" || tag=="span" || tag=="label" || tag=="button" || tag=="input" || tag=="div") {
        auto* fonts=new QPushButton(tr("Выбрать шрифт проекта…"),this);
        fonts->setObjectName("uiSelectFont");
        connect(fonts,&QPushButton::clicked,this,[this,path=selection_]{ selectProjectFont(path); });
        fields_->addRow(fonts);
    }
    if (tag=="p" || tag=="h1" || tag=="span" || tag=="label" || tag=="button") {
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
    if (tag=="template") {
        attribute(tr("Имя шаблона"),"src");
        auto* pick=new QPushButton(tr("Подключить и выбрать шаблон…"),this);
        connect(pick,&QPushButton::clicked,this,[this,path=selection_]{ chooseUiLink("text/template",path); });
        fields_->addRow(pick);
    }

    if (preview_ && !id.isEmpty()) {
        if (const auto bounds=preview_->ui.layout(id.toStdString())) {
            fields_->addRow(tr("Размер в предпросмотре"),
                new QLabel(QString("%1 × %2 px").arg(bounds->bounds.w,0,'f',0).arg(bounds->bounds.h,0,'f',0),this));
            fields_->addRow(tr("Область содержимого"),
                new QLabel(QString("%1 × %2 px").arg(bounds->content.w,0,'f',0).arg(bounds->content.h,0,'f',0),this));
            if (bounds->overflow.x>.5f || bounds->overflow.y>.5f)
                fields_->addRow(tr("Переполнение"),new QLabel(QString("%1 × %2 px").arg(bounds->overflow.x,0,'f',0)
                                                                              .arg(bounds->overflow.y,0,'f',0),this));
        }
        for (const auto& [label,key]:{std::pair{tr("Мин. ширина"),"min-width"},std::pair{tr("Макс. ширина"),"max-width"},
                                     std::pair{tr("Мин. высота"),"min-height"},std::pair{tr("Макс. высота"),"max-height"}}) {
            const auto property=preview_->ui.property(id.toStdString(),key);
            if (property && (property->inlineStyle || !property->selector.empty())) {
                auto* rule=new QLabel(string(property->value)+(property->selector.empty()?QString{}:" · "+string(property->selector)),this);
                rule->setTextFormat(Qt::PlainText);
                fields_->addRow(label,rule);
            }
        }
    }
    inspectComponents(element);
    inspectFlex(element);
    const auto styles={
        std::pair{"Фон","background-color"},std::pair{"Декоратор RCSS","decorator"},std::pair{"Рамка","border"},
        std::pair{"Скругление","border-radius"},std::pair{"Прозрачность","opacity"}
    };
    auto* ruleMenu=new QMenu(this);
    for (const auto& [label,name] : styles) {
        const auto local=styleValue(element,name);
        auto computed=QString{};
        if (preview_ && !id.isEmpty()) {
            if (const auto property=preview_->ui.property(id.toStdString(),name)) {
                computed=property->inlineStyle?tr("Локально: %1").arg(string(property->value)):
                    property->file.empty()?tr("Вычислено: %1").arg(string(property->value)):
                    tr("%1 · %2 (%3:%4)").arg(string(property->value),string(property->selector),
                        QString::fromStdU16String(fs::path(property->file).filename().u16string())).arg(property->line);
                if (editStyle && !property->inlineStyle && fs::path(property->file).extension()==".rcss" && !property->selector.empty())
                    ruleMenu->addAction(tr("%1 · %2").arg(tr(label),string(property->selector)),this,
                        [this,name=QString::fromLatin1(name),value=*property]{ editSharedStyle(name,value); });
            }
        }
        input(tr(label),local,QString::fromLatin1(name),[name](QDomElement& part,const QString& value){ setInlineStyle(part,name,value); },computed);
    }
    if (ruleMenu->isEmpty()) delete ruleMenu;
    else {
        auto* button=new QPushButton(tr("Изменить общее правило…"));
        button->setObjectName("uiEditSharedStyle");
        ruleMenu->setParent(button);
        button->setMenu(ruleMenu);
        fields_->addRow(button);
    }
}

void UiEditor::editSharedStyle(const QString& name,const UiProperty& property) {
    try {
        auto path=fs::path(property.file);
        if (path.is_relative()) path=root_/path;
        path=fs::weakly_canonical(path);
        if (!containsPath(root_/"Assets",path)) throw std::runtime_error("Choose a shared RCSS rule in Assets");
        const auto sources=sourceOverrides?sourceOverrides():UiSources{};
        const auto draft=sources.find(path);
        const auto before=draft==sources.end()?readText(path):draft->second;
        auto source=string(before);
        const auto selector=string(property.selector).trimmed();
        const QRegularExpression rule(QString(R"((?:^|[{}])\s*%1\s*\{([^{}]*)\})").arg(QRegularExpression::escape(selector)));
        auto matches=rule.globalMatch(source);
        QRegularExpressionMatch block;
        qsizetype best=source.size();
        while (matches.hasNext()) {
            auto candidate=matches.next();
            const auto line=source.first(candidate.capturedStart(1)).count('\n')+1;
            const auto distance=std::abs(line-property.line);
            if (distance<best) { best=distance; block=std::move(candidate); }
        }
        if (!block.hasMatch()) throw std::runtime_error("Open the RCSS source to edit this complex selector");
        const auto body=block.captured(1);
        const QRegularExpression declaration(QString(R"((?:^|;)\s*%1\s*:\s*([^;]+))").arg(QRegularExpression::escape(name)));
        auto declarations=declaration.globalMatch(body);
        QRegularExpressionMatch match;
        while (declarations.hasNext()) match=declarations.next();
        if (!match.hasMatch()) throw std::runtime_error("Open the RCSS source to edit this shorthand declaration");
        bool accepted=false;
        const auto original=match.captured(1).trimmed();
        const auto value=QInputDialog::getText(this,tr("Общее правило RCSS"),
            tr("%1 · %2\nПравка применяется ко всем элементам, которые используют этот селектор.").arg(selector,name),
            QLineEdit::Normal,original,&accepted).trimmed();
        if (!accepted || value==original) return;
        if (value.isEmpty() || value.contains(QRegularExpression("[;{}\\r\\n]")))
            throw std::runtime_error("Enter a single RCSS property value");
        const auto start=block.capturedStart(1)+match.capturedStart(1);
        source.replace(start,original.size(),value);
        editStyle(path,before,source.toStdString());
    } catch (const std::exception& error) { showError(studioDiagnostic(error.what())); }
}

QFormLayout* UiEditor::componentForm(const QString& name,const QString& id,std::function<void()> remove) {
    auto* card=new QFrame;
    card->setObjectName("inspectorCard");
    card->setProperty("uiComponent",id);
    auto* rows=new QVBoxLayout(card);
    rows->setContentsMargins(2,2,2,2);
    rows->setSpacing(1);
    auto* bar=new QWidget(card);
    bar->setObjectName("inspectorSectionHeader");
    auto* header=new QHBoxLayout(bar);
    header->setContentsMargins(0,0,2,0);
    auto* disclosure=new InspectorDisclosure(name,id,bar);
    disclosure->setChecked(true);
    disclosure->setObjectName("ui.component."+id);
    header->addWidget(disclosure,1);
    if (remove) {
        auto* button=new QPushButton(QStringLiteral("×"),bar);
        button->setObjectName(id=="flex"?"ui.removeFlex":"ui.removeComponent."+id);
        button->setAccessibleName(tr("Удалить %1").arg(name));
        button->setProperty("inspectorRole","sectionMenu");
        connect(button,&QPushButton::clicked,this,std::move(remove));
        header->addWidget(button);
    }
    rows->addWidget(bar);
    auto* content=new QWidget(card);
    auto* form=new QFormLayout(content);
    form->setContentsMargins(6,4,6,6);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    rows->addWidget(content);
    connect(disclosure,&QPushButton::toggled,content,&QWidget::setVisible);
    fields_->addRow(card);
    return form;
}

void UiEditor::editComponent(const QString& path,const std::function<void(QDomElement&)>& edit) {
    if (!syncDocument()) return;
    auto target=elementAt(markup_,path);
    if (target.isNull()) return;
    edit(target);
    commit();
}

void UiEditor::editNineSlice(const QString& path,const QDomElement& element) {
    auto asset=fs::path(element.attribute("data-cn-image").toStdU16String());
    if (asset.is_absolute()) asset=asset.relative_path();
    auto file=(root_/asset).lexically_normal();
    if (!fs::is_regular_file(file)) file=(path_.parent_path()/asset).lexically_normal();
    if (!containsPath(root_/"Assets",file)) {
        showError(tr("Выберите PNG из Assets для 9-slice."));
        return;
    }
    QImage image(QString::fromStdU16String(file.u16string()));
    const auto region=pixelValues(element.attribute("data-cn-region"));
    if (image.isNull()) {
        showError(tr("Не удалось прочитать изображение 9-slice."));
        return;
    }
    if (region[2] || region[3]) {
        const QRect area(region[0],region[1],region[2],region[3]);
        if (area.isEmpty() || !image.rect().contains(area)) {
            showError(tr("Фрагмент атласа выходит за границы изображения."));
            return;
        }
        image=image.copy(area);
    }
    const auto imageSize=image.size();
    auto values=pixelValues(element.attribute("data-cn-slices"));
    QDialog dialog(this);
    dialog.setObjectName("ui.nineSlice.dialog");
    dialog.setWindowTitle(tr("Границы 9-slice"));
    auto* layout=new QVBoxLayout(&dialog);
    auto* content=new QHBoxLayout;
    layout->addLayout(content);
    auto* guides=new SliceGuides(std::move(image),values,&dialog);
    content->addWidget(guides,1);
    auto* controls=new QFormLayout;
    content->addLayout(controls);
    const QStringList labels{tr("Сверху"),tr("Справа"),tr("Снизу"),tr("Слева")};
    std::array<QSpinBox*,4> fields{};
    for (int i=0;i<4;++i) {
        auto* field=fields[i]=new QSpinBox(&dialog);
        field->setObjectName("ui.nineSlice.dialog."+QString::number(i));
        field->setRange(0,std::max(values[i],i%2?imageSize.width()-1:imageSize.height()-1));
        field->setValue(values[i]);
        field->setSuffix(tr(" px"));
        controls->addRow(labels[i],field);
    }
    auto* density=new QComboBox(&dialog);
    density->addItems({"1×","2×"});
    controls->addRow(tr("Плотность"),density);
    auto* status=new QLabel(&dialog);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* samples=new QHBoxLayout;
    layout->addLayout(samples);
    std::array<QLabel*,3> results{};
    for (auto& sample:results) {
        sample=new QLabel(&dialog);
        sample->setAlignment(Qt::AlignCenter);
        sample->setMinimumSize(120,54);
        samples->addWidget(sample);
    }
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    const QSize target(620,248);
    Preview live(target,root_,font_);
    const auto refresh=[&]{
        for (int i=0;i<4;++i) values[i]=fields[i]->value();
        guides->setSlices(values);
        const bool valid=validSlices(imageSize,values);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(valid);
        if (!valid) {
            status->setText(tr("Границы пересекаются. Оставьте хотя бы один пиксель в центре."));
            for (auto* sample:results) sample->clear();
            return;
        }
        const int scale=density->currentIndex()+1;
        const int horizontal=values[1]+values[3],vertical=values[0]+values[2];
        status->setText(tr("Краям нужно %1 × %2 px. Область текста зависит от внутренних отступов элемента.")
                        .arg(horizontal*scale).arg(vertical*scale));
        const std::array<QSize,3> sizes{{{std::max(1,horizontal-2),std::max(1,vertical-2)},
                                         {std::max(48,horizontal+1),std::max(20,vertical+1)},
                                         {std::max(92,horizontal+24),std::max(32,vertical+12)}}};
        QDomDocument document;
        auto root=document.createElement("rml");
        root.setAttribute("role","rpg");
        root.setAttribute("version","2");
        document.appendChild(root);
        auto body=document.createElement("body");
        body.setAttribute("style","margin: 0;");
        root.appendChild(body);
        for (int i=0;i<3;++i) {
            auto panel=document.createElement("div");
            for (const auto* key:{"data-cn-image","data-cn-region","data-cn-sampling","data-cn-tint"})
                setXmlAttribute(panel,key,element.attribute(key));
            panel.setAttribute("data-cn-image",QString::fromStdU16String(file.lexically_relative(root_).u16string()));
            panel.setAttribute("data-cn-slices",pixelText(values));
            panel.setAttribute("style",QString("position:absolute; left:%1px; top:0; width:%2px; height:%3px;")
                .arg(i*206).arg(std::min(204,sizes[i].width()*scale)).arg(std::min(248,sizes[i].height()*scale)));
            body.appendChild(panel);
        }
        live.ui.close("slices");
        live.ui.open("slices",uiDocument(path_,document.toString().toStdString()));
        SDL_SetRenderDrawColor(live.renderer.get(),37,41,49,255);
        SDL_RenderClear(live.renderer.get());
        live.ui.render(target.width(),target.height(),float(scale));
        SDL_RenderPresent(live.renderer.get());
        const QImage rendered(static_cast<const uchar*>(live.target->pixels),live.target->w,live.target->h,
                              live.target->pitch,QImage::Format_RGBA8888);
        for (int i=0;i<3;++i) {
            const auto width=std::min(204,sizes[i].width()*scale);
            const auto height=std::min(248,sizes[i].height()*scale);
            results[i]->setPixmap(QPixmap::fromImage(rendered.copy(i*206,0,width,height)));
            results[i]->setToolTip(tr("Образец %1 × %2 px").arg(width).arg(height));
        }
    };
    guides->moved=[&](int side,int value){ fields[side]->setValue(value); };
    for (auto* field:fields) connect(field,&QSpinBox::valueChanged,&dialog,refresh);
    connect(density,&QComboBox::currentIndexChanged,&dialog,refresh);
    refresh();
    if (dialog.exec()==QDialog::Accepted)
        editComponent(path,[&](QDomElement& target){ target.setAttribute("data-cn-slices",pixelText(values)); });
}

void UiEditor::inspectComponents(const QDomElement& element) {
    const auto path=selection_;
    const auto tag=element.tagName();
    const auto edit=[this,path](const QString& name,const QString& value,bool style){
        editComponent(path,[&](QDomElement& target){
            if (style) setInlineStyle(target,name,value);
            else if (name=="data-cn-image") target.setAttribute(name,value);
            else setXmlAttribute(target,name,value);
        });
    };
    const auto entry=[&](QFormLayout* form,const QString& label,const QString& key,
                         bool style=false,const QString& hint=QString{}) {
        auto* field=new QLineEdit(style?styleValue(element,key):element.attribute(key));
        field->setObjectName("ui.componentField."+key);
        field->setAccessibleName(label);
        field->setPlaceholderText(hint);
        connect(field,&QLineEdit::editingFinished,this,[field,key,style,edit]{
            if (field->isModified()) edit(key,field->text(),style);
        });
        form->addRow(label,field);
        return field;
    };
    using Options=std::initializer_list<std::pair<QString,const char*>>;
    const auto choice=[&](QFormLayout* form,const QString& label,const QString& key,
                          Options options,bool style=false) {
        auto* field=new InspectorChoice;
        field->setObjectName("ui.componentField."+key);
        field->setAccessibleName(label);
        for (const auto& [title,value] : options) field->addItem(title,QString::fromLatin1(value));
        field->setCurrentIndex(std::max(0,field->findData(style?effectiveStyle(element,key.toLatin1().constData()):element.attribute(key))));
        connect(field,&QComboBox::activated,this,[field,key,style,edit](int index){
            edit(key,field->itemData(index).toString(),style);
        });
        form->addRow(label,field);
    };
    const bool text=tag=="p" || tag=="h1" || tag=="span" || tag=="label" || tag=="button";
    if (text) {
        auto* form=componentForm(tr("Текст"),"text");
        choice(form,tr("По горизонтали"),legacy_?"align":"text-align",
               {{tr("По умолчанию"),""},{tr("Влево"),"left"},{tr("По центру"),"center"},{tr("Вправо"),"right"}},!legacy_);
        if (!legacy_) {
            choice(form,tr("По вертикали"),"data-cn-text-vertical",
                   {{tr("По умолчанию"),""},{tr("Сверху"),"start"},{tr("По центру"),"center"},{tr("Снизу"),"end"}});
            choice(form,tr("Перенос"),"white-space",{{tr("По умолчанию"),""},{tr("Переносить"),"normal"},
                   {tr("Одна строка"),"nowrap"},{tr("Сохранять переносы"),"pre-wrap"}},true);
            choice(form,tr("Переполнение"),"data-cn-text-overflow",
                   {{tr("По умолчанию"),""},{tr("Многоточие"),"ellipsis"}});
            entry(form,tr("Шрифт"),"font-family",true);
            entry(form,tr("Размер"),"font-size",true,"18dp");
            entry(form,tr("Цвет"),"color",true,"#FFFFFF");
            choice(form,tr("Начертание"),"font-style",{{tr("По умолчанию"),""},{tr("Обычное"),"normal"},{tr("Курсив"),"italic"}},true);
            entry(form,tr("Насыщенность"),"font-weight",true,"400");
            entry(form,tr("Межстрочный интервал"),"line-height",true,"1.2");
            entry(form,tr("Межбуквенный интервал"),"letter-spacing",true,"0dp");
        }
    }
    if (legacy_ || tag=="template") return;
    if (tag!="body") {
        auto* layout=componentForm(tr("Размер и положение"),"layout");
        choice(layout,tr("Позиция"),"position",{{tr("В потоке"),""},{tr("Относительная"),"relative"},
               {tr("От краёв родителя"),"absolute"},{tr("От краёв Canvas"),"fixed"}},true);
        const auto position=effectiveStyle(element,"position");
        if (position=="absolute" || position=="fixed" || position=="relative") {
            for (const auto& [label,key] : {std::pair{tr("Сверху"),"top"},std::pair{tr("Справа"),"right"},
                 std::pair{tr("Снизу"),"bottom"},std::pair{tr("Слева"),"left"}})
                entry(layout,label,key,true,tr("auto, 16dp или 10%"));
            if (position=="absolute") {
                auto* anchorParent=new QPushButton(tr("Привязать к прямому родителю"),this);
                connect(anchorParent,&QPushButton::clicked,this,[this,path]{
                    editComponent(path,[](QDomElement& target){
                        auto parent=target.parentNode().toElement();
                        if (!parent.isNull() && styleValue(parent,"position").isEmpty())
                            setInlineStyle(parent,"position","relative");
                    });
                });
                layout->addRow(anchorParent);
            }
        }
        for (const auto& [label,key] : {std::pair{tr("Ширина"),"width"},std::pair{tr("Высота"),"height"},
             std::pair{tr("Мин. ширина"),"min-width"},std::pair{tr("Макс. ширина"),"max-width"},
             std::pair{tr("Мин. высота"),"min-height"},std::pair{tr("Макс. высота"),"max-height"},
             std::pair{tr("Внешние отступы"),"margin"},std::pair{tr("Внутренние отступы"),"padding"},
             std::pair{tr("Порядок слоёв"),"z-index"}})
            entry(layout,label,key,true,(QString(key)=="z-index")?"0":tr("auto, 120dp или 50%"));
    }
    const bool grid=element.hasAttribute("data-cn-columns");
    const bool scroll=element.hasAttribute("data-cn-scroll") || !effectiveStyle(element,"overflow-x").isEmpty() ||
        !effectiveStyle(element,"overflow-y").isEmpty();
    if (grid) {
        auto* form=componentForm(tr("Сетка"),"grid",[this,path]{
            editComponent(path,[](QDomElement& target){ target.removeAttribute("data-cn-columns"); });
        });
        auto* columns=new QSpinBox;
        columns->setObjectName("ui.componentField.data-cn-columns");
        columns->setRange(1,64);
        columns->setValue(element.attribute("data-cn-columns").toInt());
        connect(columns,&QSpinBox::editingFinished,this,[columns,edit]{ edit("data-cn-columns",columns->text(),false); });
        form->addRow(tr("Столбцы"),columns);
        entry(form,tr("Промежуток по X"),"column-gap",true,"0dp");
        entry(form,tr("Промежуток по Y"),"row-gap",true,"0dp");
    }
    if (scroll) {
        auto* form=componentForm(tr("Прокрутка и обрезка"),"scroll",[this,path]{
            editComponent(path,[](QDomElement& target){
                target.removeAttribute("data-cn-scroll");
                setInlineStyle(target,"overflow-x",{});
                setInlineStyle(target,"overflow-y",{});
            });
        });
        for (const auto& [label,key] : {std::pair{tr("По X"),"overflow-x"},std::pair{tr("По Y"),"overflow-y"}})
            choice(form,label,key,{{tr("По умолчанию"),""},{tr("Показывать вне рамки"),"visible"},
                {tr("Обрезать"),"hidden"},{tr("Прокручивать при переполнении"),"auto"},{tr("Всегда прокручивать"),"scroll"}},true);
    }
    if (element.hasAttribute("data-for")) {
        auto* form=componentForm(tr("Повторять из списка"),"repeat",[this,path]{
            editComponent(path,[](QDomElement& target){ target.removeAttribute("data-for"); });
        });
        entry(form,tr("Запись и источник"),"data-for",false,"row : rows");
        entry(form,tr("ID из записи"),"data-attr-id",false,"row.id");
        entry(form,tr("Действие из записи"),"data-attr-data-action",false,"row.action");
        entry(form,tr("Привязка клика"),"data-event-click",false,"inventory_slot(row.index)");
        entry(form,tr("Изображение из записи"),"data-attr-src",false,"row.image");
    }
    auto* styles=componentForm(tr("Общие стили"),"styles");
    entry(styles,tr("Классы"),"class",false,tr("Например: panel primary"));
    auto* linkStyle=new QPushButton(tr("Подключить файл стилей…"),this);
    connect(linkStyle,&QPushButton::clicked,this,[this]{ chooseUiLink("text/rcss"); });
    styles->addRow(linkStyle);
    if (element.hasAttribute("data-cn-states")) {
        auto* form=componentForm(tr("Состояния"),"states",[this,path]{
            editComponent(path,[](QDomElement& target){
                target.removeAttribute("data-cn-states");
                for (const auto* key : {"normal","hover","active","focus","disabled","selected"})
                    target.removeAttribute(QString("data-cn-state-")+key);
            });
        });
        auto* state=new InspectorChoice;
        state->setObjectName("ui.editVisualState");
        for (const auto& [label,key] : {std::pair{tr("Обычное"),"normal"},std::pair{tr("Наведение"),"hover"},
             std::pair{tr("Нажатие"),"active"},std::pair{tr("Фокус"),"focus"},
             std::pair{tr("Выбран"),"selected"},std::pair{tr("Недоступен"),"disabled"}})
            state->addItem(label,key);
        state->setCurrentIndex(std::max(0,state->findData(editState_)));
        connect(state,&QComboBox::activated,this,[this,state](int index){
            editState_=state->itemData(index).toString();
            const auto code=editState_=="normal"?QString{}:editState_;
            state_->setCurrentIndex(std::max(0,state_->findData(code)));
            QTimer::singleShot(0,this,[this]{ inspect(); });
        });
        form->addRow(tr("Редактировать"),state);
        const auto key="data-cn-state-"+editState_;
        for (const auto& [label,property] : {std::pair{tr("Фон"),"background-color"},std::pair{tr("Цвет текста"),"color"},
             std::pair{tr("Цвет изображения"),"image-color"},std::pair{tr("Рамка"),"border-color"},
             std::pair{tr("Прозрачность"),"opacity"},std::pair{tr("Трансформация"),"transform"}}) {
            auto* field=new QLineEdit(declarationValue(element.attribute(key),property));
            field->setObjectName("ui.stateField."+QString::fromLatin1(property));
            field->setAccessibleName(label);
            if (editState_=="normal") field->setPlaceholderText(effectiveStyle(element,property));
            connect(field,&QLineEdit::editingFinished,this,[this,field,path,key,property]{
                if (!field->isModified()) return;
                editComponent(path,[&](QDomElement& target){
                    setXmlAttribute(target,key,changeDeclaration(target.attribute(key),property,field->text()));
                });
            });
            form->addRow(label,field);
        }
        if (tag=="button" || tag=="input") {
            auto* disabled=new QCheckBox(tr("Недоступен с начала"),this);
            disabled->setChecked(element.hasAttribute("disabled"));
            connect(disabled,&QCheckBox::toggled,this,[this,path](bool checked){
                editComponent(path,[checked](QDomElement& target){
                    if (checked) target.setAttribute("disabled","disabled");
                    else target.removeAttribute("disabled");
                });
            });
            form->addRow(disabled);
        }
        auto* selected=new QCheckBox(tr("Выбран с начала"),this);
        selected->setChecked(element.attribute("aria-selected")=="true");
        connect(selected,&QCheckBox::toggled,this,[edit](bool checked){ edit("aria-selected",checked?"true":"",false); });
        form->addRow(selected);
    }
    const bool transitions=element.hasAttribute("data-cn-transition-ms");
    if (transitions) {
        auto* form=componentForm(tr("Переходы"),"transitions",[this,path]{
            editComponent(path,[](QDomElement& target){
                target.removeAttribute("data-cn-transition-ms");
                target.removeAttribute("data-cn-transition-easing");
                target.removeAttribute("data-cn-visible-if");
            });
        });
        auto* ms=new QSpinBox;
        ms->setRange(0,10000);
        ms->setSuffix(tr(" мс"));
        ms->setValue(element.attribute("data-cn-transition-ms").toInt());
        connect(ms,&QSpinBox::editingFinished,this,[ms,edit]{ edit("data-cn-transition-ms",QString::number(ms->value()),false); });
        form->addRow(tr("Длительность"),ms);
        entry(form,tr("Плавно показывать, если"),"data-cn-visible-if",false,tr("Условие, например can_resume"));
        choice(form,tr("Кривая"),"data-cn-transition-easing",{{tr("Плавное завершение"),"quadratic-out"},
               {tr("Равномерная"),"linear"},{tr("Мягкое начало и конец"),"quadratic-in-out"},
               {tr("Быстрое начало"),"cubic-out"},{tr("Выраженное ускорение и замедление"),"cubic-in-out"}});
    }
    const bool image=element.hasAttribute("data-cn-image");
    const bool slices=element.hasAttribute("data-cn-slices");
    if (image || tag=="img") {
        auto* form=componentForm(tr("Изображение"),"image",image?std::function<void()>{[this,path]{
            editComponent(path,[](QDomElement& target){
                for (const auto* key : {"data-cn-image","data-cn-image-mode","data-cn-sampling","data-cn-region",
                                        "data-cn-slices","data-cn-tint"})
                    target.removeAttribute(key);
            });
        }}:std::function<void()>{});
        const QString key=image?"data-cn-image":"src";
        if (image) entry(form,tr("Файл"),key);
        auto* browse=new QPushButton(tr("Выбрать изображение…"),this);
        connect(browse,&QPushButton::clicked,this,[this,key,edit]{
            const auto directory=QString::fromStdU16String((root_/"Assets").u16string());
            const auto selected=QFileDialog::getOpenFileName(this,tr("Изображение"),directory,
                tr("PNG (*.png)"));
            if (selected.isEmpty()) return;
            const fs::path file(selected.toStdU16String());
            if (!containsPath(root_/"Assets",file)) return;
            edit(key,QString::fromStdU16String(fs::relative(file,root_).generic_u16string()),false);
        });
        form->addRow(browse);
        if (image && !slices)
            choice(form,tr("Заполнение"),"data-cn-image-mode",{{tr("Растянуть"),"stretch"},{tr("Вместить"),"fit"},
                   {tr("Заполнить с обрезкой"),"fill"},{tr("Повторять"),"tile"}});
        if (image) {
            entry(form,tr("Фрагмент атласа"),"data-cn-region",false,tr("X Y ширина высота, в пикселях"));
            choice(form,tr("Фильтрация"),"data-cn-sampling",{{tr("Линейная"),"linear"},{tr("Ближайший пиксель"),"nearest"}});
        }
        entry(form,tr("Умножение цвета"),image?"data-cn-tint":"image-color",!image,"#FFFFFFFF");
    }
    if (slices) {
        auto* form=componentForm(tr("9-slice"),"nineSlice",[this,path]{
            editComponent(path,[](QDomElement& target){ target.removeAttribute("data-cn-slices"); });
        });
        constexpr auto key="data-cn-slices";
        auto* guides=new QPushButton(tr("Настроить на изображении…"));
        guides->setObjectName("ui.nineSlice.edit");
        connect(guides,&QPushButton::clicked,this,[this,path,element]{ editNineSlice(path,element); });
        form->addRow(guides);
        const auto sides=element.attribute(key).simplified().split(' ');
        const QStringList labels{tr("Сверху"),tr("Справа"),tr("Снизу"),tr("Слева")};
        for (int i=0;i<4;++i) {
            auto* field=new QSpinBox;
            field->setObjectName("ui.nineSlice."+QString::number(i));
            field->setRange(0,16384);
            field->setSuffix(" px");
            field->setValue(sides.value(i).toInt());
            connect(field,&QSpinBox::editingFinished,this,[field,path,i,key,this]{
                editComponent(path,[&](QDomElement& target){
                    const auto previous=target.attribute(key).simplified().split(' ');
                    QStringList next;
                    for (int side=0;side<4;++side)
                        next.append(QString::number(side==i?field->value():previous.value(side).toInt()));
                    target.setAttribute(key,next.join(' '));
                });
            });
            form->addRow(labels[i],field);
        }
    }
    const bool blur=element.hasAttribute("data-cn-blur-radius");
    if (blur) {
        auto* form=componentForm(tr("Размытие"),"blur",[this,path]{
            editComponent(path,[](QDomElement& target){
                target.removeAttribute("data-cn-blur-radius");
                target.removeAttribute("data-cn-blur-mode");
            });
        });
        choice(form,tr("Область"),"data-cn-blur-mode",{{tr("Слой под элементом"),"backdrop"},
            {tr("Сам элемент и его содержимое"),"content"}});
        auto* radius=new QDoubleSpinBox;
        radius->setObjectName("ui.componentField.data-cn-blur-radius");
        radius->setRange(0,48);
        radius->setDecimals(1);
        radius->setSuffix(" dp");
        radius->setValue(element.attribute("data-cn-blur-radius").toDouble());
        connect(radius,&QDoubleSpinBox::editingFinished,this,[radius,edit]{
            edit("data-cn-blur-radius",QString::number(radius->value(),'f',1),false);
        });
        form->addRow(tr("Радиус"),radius);
    }
    auto* add=new QPushButton(tr("Добавить компонент"),this);
    add->setObjectName("ui.addComponent");
    auto* menu=new QMenu(add);
    add->setMenu(menu);
    const auto addComponent=[&](const QString& name,std::function<void(QDomElement&)> change) {
        menu->addAction(name,this,[this,path,change]{ editComponent(path,change); });
    };
    if (tag!="img" && !image) addComponent(tr("Изображение"),[](QDomElement& target){
        target.setAttribute("data-cn-image","");
    });
    if (tag!="img" && !slices) addComponent(tr("9-slice"),[](QDomElement& target){
        if (!target.hasAttribute("data-cn-image")) target.setAttribute("data-cn-image","");
        target.setAttribute("data-cn-slices","4 4 4 4");
    });
    if (!grid && acceptsChild(element,false)) addComponent(tr("Сетка"),[](QDomElement& target){
        target.setAttribute("data-cn-columns","3");
    });
    if (!scroll && acceptsChild(element,false)) addComponent(tr("Прокрутка и обрезка"),[](QDomElement& target){
        target.setAttribute("data-cn-scroll","true");
        setInlineStyle(target,"overflow-y","auto");
        setInlineStyle(target,"max-height","200dp");
    });
    if (!element.hasAttribute("data-for") && tag!="body") addComponent(tr("Повторять из списка"),[](QDomElement& target){
        auto body=target.ownerDocument().documentElement().firstChildElement("body");
        if (!body.hasAttribute("data-model")) body.setAttribute("data-model","ui");
        target.setAttribute("data-for","row : rows");
    });
    if (!blur) addComponent(tr("Размытие"),[](QDomElement& target){
        target.setAttribute("data-cn-blur-radius","4");
        target.setAttribute("data-cn-blur-mode","backdrop");
    });
    if (!element.hasAttribute("data-cn-states")) addComponent(tr("Состояния"),[](QDomElement& target){
        target.setAttribute("data-cn-states","true");
    });
    if (!transitions) addComponent(tr("Переходы"),[](QDomElement& target){
        target.setAttribute("data-cn-transition-ms","180");
    });
    if (acceptsChild(element,false) && !grid && flexDirection(element).isEmpty()) {
        auto* flex=menu->addAction(tr("Flex"),this,[this,path]{ setFlexComponent(path,true); });
        flex->setObjectName("ui.addFlex");
    }
    if (!menu->isEmpty()) fields_->addRow(add);
    else delete add;
}

QString UiEditor::effectiveStyle(const QDomElement& element,const char* key) const {
    const auto local=styleValue(element,QString::fromLatin1(key));
    if (!local.isEmpty() || !preview_) return local;
    const auto id=element.attribute("id").toStdString();
    if (!id.empty()) if (const auto property=preview_->ui.property(id,key)) return string(property->value);
    return {};
}

QString UiEditor::flexDirection(const QDomElement& element) const {
    if (element.isNull()) return {};
    if (legacy_) {
        const auto mode=element.attribute("layout");
        if (mode=="column") return "column";
        return mode=="flex"?element.attribute("direction","row"):QString{};
    }
    if (element.hasAttribute("data-cn-columns") || effectiveStyle(element,"display")!="flex") return {};
    const auto direction=effectiveStyle(element,"flex-direction");
    return direction.isEmpty()?QString("row"):direction;
}

void UiEditor::setFlexComponent(const QString& path,bool enabled) {
    if (!syncDocument()) return;
    auto element=elementAt(markup_,path);
    if (element.isNull()) return;
    if (legacy_ && enabled) {
        element.setAttribute("layout","flex");
        element.setAttribute("direction","column");
        for (auto child=element.firstChildElement();!child.isNull();child=child.nextSiblingElement()) {
            if (child.attribute("space")=="parent") continue;
            child.setAttribute("space","parent");
            child.removeAttribute("x");
            child.removeAttribute("y");
        }
    } else if (legacy_) {
        const auto layout=interfaceElements(documentSource_.toStdString(),path_);
        const auto origin=legacyPosition(element,layout,true);
        for (auto child=element.firstChildElement();!child.isNull();child=child.nextSiblingElement()) {
            const auto* item=legacyElement(child,layout);
            if (!item) continue;
            child.setAttribute("space","parent");
            child.setAttribute("x",QString::number(item->bounds[0]-origin.x(),'g',9));
            child.setAttribute("y",QString::number(item->bounds[1]-origin.y(),'g',9));
            child.setAttribute("width",QString::number(item->bounds[2],'g',9));
            child.setAttribute("height",QString::number(item->bounds[3],'g',9));
        }
        for (const auto* key : {"layout","direction","gap","justify","align-items"}) element.removeAttribute(key);
    } else if (enabled) {
        setInlineStyle(element,"display","flex");
        if (styleValue(element,"flex-direction").isEmpty()) setInlineStyle(element,"flex-direction","column");
    } else {
        setInlineStyle(element,"display","block");
    }
    commit();
}

void UiEditor::inspectFlex(const QDomElement& element) {
    const auto direction=flexDirection(element);
    const auto parent=element.parentNode().toElement();
    const auto parentDirection=flexDirection(parent);
    const auto tag=element.tagName();
    const auto makeComponent=[&](const QString& name,const QString& id,bool removable) {
        return componentForm(name,id,removable?std::function<void()>{[this,path=selection_]{
            setFlexComponent(path,false);
        }}:std::function<void()>{});
    };
    const auto edit=[this,path=selection_](const QString& legacyKey,const QString& cssKey,const QString& value,bool container) {
        if (!syncDocument()) return;
        auto target=elementAt(markup_,path);
        if (target.isNull()) return;
        if (legacy_) {
            if (container && target.attribute("layout")=="column") {
                target.setAttribute("layout","flex");
                target.setAttribute("direction","column");
            }
            setXmlAttribute(target,legacyKey,value);
        } else setInlineStyle(target,cssKey,value);
        commit();
    };
    const auto valueFor=[&](const char* legacyKey,const char* cssKey,const QString& fallback) {
        const auto value=legacy_?element.attribute(legacyKey):effectiveStyle(element,cssKey);
        return value.isEmpty()?fallback:value;
    };
    using Options=std::initializer_list<std::pair<QString,const char*>>;
    const auto choice=[&](QFormLayout* form,const QString& label,const char* legacyKey,const char* cssKey,
                          Options options,const QString& fallback,bool container) {
        auto* field=new InspectorChoice;
        field->setObjectName(QStringLiteral("ui.flex.")+QString::fromLatin1(cssKey));
        field->setAccessibleName(label);
        for (const auto& [title,value] : options) field->addItem(title,QString::fromLatin1(value));
        field->setCurrentIndex(std::max(0,field->findData(valueFor(legacyKey,cssKey,fallback))));
        connect(field,&QComboBox::activated,this,[field,edit,legacyKey,cssKey,container](int index){
            edit(QString::fromLatin1(legacyKey),QString::fromLatin1(cssKey),field->itemData(index).toString(),container);
        });
        form->addRow(label,field);
    };
    const auto entry=[&](QFormLayout* form,const QString& label,const char* legacyKey,const char* cssKey,
                         const QString& fallback,bool container) {
        auto* field=new QLineEdit;
        field->setObjectName(QStringLiteral("ui.flex.")+QString::fromLatin1(cssKey));
        field->setAccessibleName(label);
        const auto local=legacy_?element.attribute(legacyKey):styleValue(element,QString::fromLatin1(cssKey));
        field->setText(local);
        field->setPlaceholderText(valueFor(legacyKey,cssKey,fallback));
        connect(field,&QLineEdit::editingFinished,this,[field,edit,legacyKey,cssKey,container]{
            if (field->isModified()) edit(QString::fromLatin1(legacyKey),QString::fromLatin1(cssKey),field->text(),container);
        });
        form->addRow(label,field);
    };
    if (!direction.isEmpty()) {
        auto* form=makeComponent(tr("Flex"),"flex",true);
        if (legacy_)
            choice(form,tr("Направление"),"direction","flex-direction",{{tr("Строка"),"row"},{tr("Столбец"),"column"}},direction,true);
        else
            choice(form,tr("Направление"),"direction","flex-direction",{{tr("Строка"),"row"},{tr("Столбец"),"column"},
                {tr("Строка в обратном порядке"),"row-reverse"},{tr("Столбец в обратном порядке"),"column-reverse"}},direction,true);
        entry(form,tr("Интервал"),"gap","gap",legacy_?QString("0"):QString("0px"),true);
        choice(form,tr("Вдоль оси"),"justify","justify-content",{{tr("К началу"),"flex-start"},{tr("По центру"),"center"},
            {tr("К концу"),"flex-end"},{tr("Равные интервалы между"),"space-between"},
            {tr("Половина интервала по краям"),"space-around"},{tr("Равные интервалы везде"),"space-evenly"}},"flex-start",true);
        if (legacy_)
            choice(form,tr("Поперёк оси"),"align-items","align-items",{{tr("К началу"),"flex-start"},{tr("По центру"),"center"},
                {tr("К концу"),"flex-end"},{tr("Растянуть"),"stretch"}},"flex-start",true);
        else {
            choice(form,tr("Поперёк оси"),"align-items","align-items",{{tr("Растянуть"),"stretch"},{tr("К началу"),"flex-start"},
                {tr("По центру"),"center"},{tr("К концу"),"flex-end"},{tr("По базовой линии"),"baseline"}},"stretch",true);
            choice(form,tr("Перенос"),"wrap","flex-wrap",{{tr("Без переноса"),"nowrap"},{tr("Переносить"),"wrap"},
                {tr("Переносить в обратном порядке"),"wrap-reverse"}},"nowrap",true);
        }
    } else if (legacy_ && (tag=="div" || tag=="button")) {
        auto* add=new QPushButton(tr("Добавить компонент"));
        add->setObjectName("ui.addComponent");
        auto* menu=new QMenu(add);
        auto* flex=menu->addAction(tr("Flex"),this,[this,path=selection_]{ setFlexComponent(path,true); });
        flex->setObjectName("ui.addFlex");
        add->setMenu(menu);
        fields_->addRow(add);
    }
    if (!parentDirection.isEmpty()) {
        auto* form=makeComponent(tr("Элемент Flex"),"flexItem",false);
        entry(form,tr("Базовый размер"),"basis","flex-basis","auto",false);
        const auto axis=parentDirection=="column"?"height":"width";
        const bool fills=legacy_ && element.attribute(axis)=="fill";
        entry(form,tr("Расширение"),"grow","flex-grow",fills?QString("1"):QString("0"),false);
        entry(form,tr("Сжатие"),"shrink","flex-shrink","1",false);
        choice(form,tr("Поперёк оси"),"align-self","align-self",{{tr("Как у группы"),"auto"},{tr("К началу"),"flex-start"},
            {tr("По центру"),"center"},{tr("К концу"),"flex-end"},{tr("Растянуть"),"stretch"}},"auto",false);
    }
}

QDomElement UiEditor::selected() const { return elementAt(markup_,selection_); }

void UiEditor::commit() {
    if (!valid_) return;
    const auto text=markup_.toString(2);
    if (text==documentSource_) return;
    try {
        if (legacy_) interfaceElements(text.toStdString(),path_);
        else uiDocument(path_,text.toStdString());
    } catch (const std::exception& error) {
        showError(studioDiagnostic(error.what()));
        const auto original=source_->toPlainText();
        markup_.setContent(original,QDomDocument::ParseOption::PreserveSpacingOnlyNodes);
        return;
    }
    QTextCursor cursor(source_->document());
    cursor.beginEditBlock();
    cursor.select(QTextCursor::Document);
    cursor.insertText(text);
    cursor.endEditBlock();
    documentSource_=text;
    rebuildTree();
    refresh();
}

void UiEditor::addElement(const QString& kind) {
    if (!syncDocument()) return;
    const auto childTag=kind=="Label"?"p":kind=="Image" && legacy_?"img":kind=="Button"?"button":
        kind=="Progress Bar"?"progress":kind=="Template"?"template":"div";
    auto parent=selected();
    if (parent.tagName()=="rml") parent=parent.firstChildElement("body");
    while (!parent.isNull() && !acceptsChild(parent,interactiveTag(childTag))) parent=parent.parentNode().toElement();
    if (parent.isNull()) return;
    const bool buttonLabel=parent.tagName()=="button" && kind=="Label";
    auto element=markup_.createElement(buttonLabel && !legacy_?"span":childTag);
    const auto prefix=kind.toLower().replace(' ','-');
    QString id;
    QSet<QString> ids;
    visitElements(markup_.documentElement(),[&](const QDomElement& node){ ids.insert(node.attribute("id")); });
    for (int number=1;;++number) {
        id=prefix+QString::number(number);
        if (!ids.contains(id)) break;
    }
    element.setAttribute("id",id);
    if (legacy_) {
        const auto direction=flexDirection(parent);
        element.setAttribute("x",buttonLabel || !direction.isEmpty()?"0":"16");
        if (direction!="column") element.setAttribute("y",buttonLabel || !direction.isEmpty()?"0":"16");
        element.setAttribute("width",buttonLabel || direction=="column"?"fill":"120");
        element.setAttribute("height",buttonLabel?"fill":"28");
        if (parent.tagName()!="body") element.setAttribute("space","parent");
        if (buttonLabel) {
            if (!parent.hasAttribute("padding") && parent.firstChildElement().isNull()) parent.setAttribute("padding","5 2 0");
            element.setAttribute("align","center");
        }
        if (kind=="Container") element.setAttribute("background","#1E151EED");
    } else if (kind=="Container") element.setAttribute("style","min-height: 24dp;");
    if (kind=="Image" && !legacy_) {
        element.setAttribute("data-cn-image","");
        element.setAttribute("style","width: 96dp; height: 64dp; pointer-events: none;");
    }
    if (kind=="Grid") element.setAttribute("data-cn-columns","3");
    if (kind=="Repeated List") {
        auto body=markup_.documentElement().firstChildElement("body");
        if (!body.hasAttribute("data-model")) body.setAttribute("data-model","ui");
        auto row=markup_.createElement("p");
        row.setAttribute("id",id+"-row");
        row.setAttribute("data-for","row : rows");
        row.appendChild(markup_.createTextNode("{{row.title}}"));
        element.appendChild(row);
    }
    if (kind=="Scroll View") {
        element.setAttribute("style","overflow-y: auto; max-height: 200dp; min-height: 24dp;");
        element.setAttribute("data-cn-scroll","true");
    }
    if (kind=="Label" || kind=="Button") {
        auto text=tr("Текст");
        if (buttonLabel && parent.firstChildElement().isNull()) {
            const auto caption=parent.text();
            if (!caption.trimmed().isEmpty()) {
                text=caption;
                while (!parent.firstChild().isNull()) parent.removeChild(parent.firstChild());
                const auto key=parent.attribute("data-loc",legacy_ && parent.attribute("id")=="new-game"?"new_game":"");
                if (!key.isEmpty()) {
                    element.setAttribute("data-loc",key);
                    parent.removeAttribute("data-loc");
                }
            }
        }
        element.appendChild(markup_.createTextNode(text));
    }
    if (kind=="Progress Bar") {
        element.setAttribute("value","50");
        element.setAttribute("max","100");
    }
    parent.appendChild(element);
    selection_=nodePath(element);
    commit();
}

void UiEditor::moveElement(const QString& from,const QString& to,bool inside,bool after) {
    if (from.isEmpty() || from==to || to.startsWith(from+'/') || !syncDocument()) return;
    auto item=elementAt(markup_,from);
    auto target=to.isEmpty()?markup_.documentElement().firstChildElement("body"):elementAt(markup_,to);
    if (item.isNull() || target.isNull() || item.tagName()=="body") return;
    if (target.tagName()=="body") inside=true;
    auto parent=inside?target:target.parentNode().toElement();
    bool interactive=false;
    visitElements(item,[&](const QDomElement& element){ interactive|=interactiveTag(element.tagName()); });
    if (!acceptsChild(parent,interactive)) return;
    if (legacy_ && parent!=item.parentNode()) {
        const auto layout=interfaceElements(documentSource_.toStdString(),path_);
        const auto position=legacyPosition(item,layout)-legacyPosition(parent,layout,true);
        const auto direction=flexDirection(parent);
        item.setAttribute("x",direction.isEmpty()?QString::number(position.x(),'g',9):QString("0"));
        setXmlAttribute(item,"y",direction=="column"?QString{}:direction=="row"?QString("0"):QString::number(position.y(),'g',9));
        setXmlAttribute(item,"space",parent.tagName()=="body"?QString{}:QString("parent"));
    }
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
    } catch (const std::exception& error) { showError(studioDiagnostic(error.what())); }
}

void UiEditor::chooseUiLink(const QString& type,const QString& elementPath) {
    const bool isTemplate=type=="text/template";
    const auto origin=QString::fromStdU16String(path_.parent_path().u16string());
    const auto selected=QFileDialog::getOpenFileName(this,isTemplate?tr("Шаблон интерфейса"):tr("Файл стилей"),origin,
        isTemplate?tr("Шаблон RML (*.rml)"):tr("Таблица стилей (*.rcss)"));
    if (selected.isEmpty()) return;
    try {
        const fs::path file(selected.toStdU16String());
        if (!containsPath(root_/"Assets",file)) throw std::runtime_error(tr("Выберите файл из папки Assets проекта").toStdString());
        const auto relative=QString::fromStdU16String(fs::relative(file,path_.parent_path()).generic_u16string());
        QString name;
        if (isTemplate) {
            const auto sources=sourceOverrides?sourceOverrides():UiSources{};
            const auto draft=sources.find(fs::weakly_canonical(file));
            QDomDocument templateDoc;
            if (!templateDoc.setContent(string(draft==sources.end()?readText(file):draft->second)) ||
                templateDoc.documentElement().tagName()!="template" ||
                (name=templateDoc.documentElement().attribute("name")).isEmpty())
                throw std::runtime_error(tr("В файле ожидается корневой элемент template с именем").toStdString());
        }
        editComponent(elementPath,[&](QDomElement& part){
            linkUiAsset(part.ownerDocument().documentElement(),relative,type);
            if (isTemplate && part.tagName()=="template") part.setAttribute("src",name);
        });
    } catch (const std::exception& error) { showError(studioDiagnostic(error.what())); }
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
