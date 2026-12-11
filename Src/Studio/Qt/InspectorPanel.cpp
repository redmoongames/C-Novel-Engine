#include "Core/ItemContainers.hpp"
#include "Core/Production.hpp"
#include "Core/AssetPackage.hpp"
#include "Core/Construction.hpp"
#include "Studio/Qt/InspectorPanel.hpp"
#include "Studio/Qt/StudioTranslator.hpp"
#include "Studio/Qt/InspectorControls.hpp"
#include "Studio/Qt/GizmoIcon.hpp"
#include "Studio/Qt/StudioComponentFiles.hpp"
#include "Studio/MapPlacement.hpp"
#include "Studio/HierarchyEditing.hpp"
#include "Studio/SceneEditing.hpp"
#include "Studio/Qt/InteractionEditor.hpp"
#include "Studio/Qt/SmartTileEditor.hpp"
#include "Core/Gameplay.hpp"
#include "Core/GameScreen.hpp"
#include "Core/Inventory.hpp"
#include "Core/Interface.hpp"
#include "Core/MapInstance.hpp"
#include "Core/Novel.hpp"
#include "Core/SmartTile.hpp"
#include "Core/SceneAsset.hpp"
#include "World/Map2D.hpp"

#include <QColorDialog>
#include <QDoubleSpinBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <algorithm>
#include <cmath>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QInputDialog>
#include <QLineEdit>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLocale>
#include <QPointer>
#include <QTimer>
#include <QApplication>
#include <memory>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QStyle>
#include <QToolButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace cn::studio::qt {
namespace {
QString string(const std::string& value) { return QString::fromStdString(value); }
QString pathString(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }

std::optional<Json> editSpawnPoints(QWidget* parent,const Json& points) {
    try { validateMapSpawnPoints(points); }
    catch (const std::exception& error) {
        QMessageBox::warning(parent,QObject::tr("Точки появления экземпляра"),studioDiagnostic(error.what()));
        return std::nullopt;
    }
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Точки появления экземпляра"));
    auto* layout=new QVBoxLayout(&dialog);
    auto* table=new QTableWidget(0,3,&dialog);
    table->setObjectName("mapSpawnPoints");
    table->setHorizontalHeaderLabels({QObject::tr("Имя"),QStringLiteral("X"),QStringLiteral("Y")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    layout->addWidget(table);
    const auto addRow=[&](const QString& name,const QString& x,const QString& y) {
        const auto row=table->rowCount();
        table->insertRow(row);
        table->setItem(row,0,new QTableWidgetItem(name));
        table->setItem(row,1,new QTableWidgetItem(x));
        table->setItem(row,2,new QTableWidgetItem(y));
    };
    for (const auto& [name,point]:points.items())
        addRow(string(name),QString::number(point.at(0).get<double>(),'g',16),QString::number(point.at(1).get<double>(),'g',16));
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    auto* add=buttons->addButton(QObject::tr("Добавить"),QDialogButtonBox::ActionRole);
    auto* remove=buttons->addButton(QObject::tr("Удалить"),QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    QObject::connect(add,&QPushButton::clicked,&dialog,[&]{
        addRow({},QStringLiteral("0"),QStringLiteral("0"));
        table->editItem(table->item(table->rowCount()-1,0));
    });
    QObject::connect(remove,&QPushButton::clicked,&dialog,[&]{ if (table->currentRow()>=0) table->removeRow(table->currentRow()); });
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    auto updated=Json::object();
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dialog,[&]{
        updated=Json::object();
        for (int row=0;row<table->rowCount();++row) {
            const auto name=table->item(row,0)->text().trimmed().toStdString();
            bool hasX=false,hasY=false;
            const auto x=table->item(row,1)->text().toFloat(&hasX),y=table->item(row,2)->text().toFloat(&hasY);
            if (name.empty() || updated.contains(name) || !hasX || !hasY || !std::isfinite(x) || !std::isfinite(y)) {
                QMessageBox::warning(&dialog,dialog.windowTitle(),QObject::tr("Укажите уникальные имена и числовые координаты X и Y."));
                return;
            }
            updated[name]={x,y};
        }
        dialog.accept();
    });
    return dialog.exec()==QDialog::Accepted?std::optional(std::move(updated)):std::nullopt;
}

std::optional<Json> editColliderBounds(QWidget* parent,const Json& bounds) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Границы коллайдера"));
    auto* layout=new QFormLayout(&dialog);
    const QString labels[]{QObject::tr("Смещение X"),QObject::tr("Смещение Y"),
                           QObject::tr("Ширина"),QObject::tr("Высота")};
    QDoubleSpinBox* fields[4];
    for (int i=0;i<4;++i) {
        fields[i]=new QDoubleSpinBox(&dialog);
        fields[i]->setObjectName(QStringLiteral("colliderBound%1").arg(i));
        fields[i]->setDecimals(2);
        fields[i]->setRange(i<2?-100000.:.01,100000.);
        fields[i]->setValue(bounds.at(i).get<double>());
        layout->addRow(labels[i],fields[i]);
    }
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    auto* reset=buttons->addButton(QObject::tr("Из спрайта"),QDialogButtonBox::ResetRole);
    constexpr int defaultBounds=QDialog::Accepted+1;
    layout->addRow(buttons);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    QObject::connect(reset,&QPushButton::clicked,&dialog,[&]{ dialog.done(defaultBounds); });
    const auto result=dialog.exec();
    if (result==defaultBounds) return Json(nullptr);
    if (result!=QDialog::Accepted) return std::nullopt;
    auto updated=Json::array();
    for (auto* field:fields) updated.push_back(field->value());
    return updated;
}

using Choices=std::vector<std::pair<QString,Json>>;

class InspectorNumber final : public QDoubleSpinBox {
public:
    using QDoubleSpinBox::QDoubleSpinBox;

protected:
    QString textFromValue(double value) const override {
        auto display=locale();
        display.setNumberOptions(display.numberOptions()|QLocale::OmitGroupSeparator);
        auto text=display.toString(value,'f',decimals());
        const auto separator=locale().decimalPoint();
        if (text.contains(separator)) {
            while (text.endsWith(locale().zeroDigit())) text.chop(locale().zeroDigit().size());
            if (text.endsWith(separator)) text.chop(separator.size());
        }
        return text;
    }

    void resizeEvent(QResizeEvent* event) override {
        QDoubleSpinBox::resizeEvent(event);
        lineEdit()->setGeometry(rect().adjusted(6,2,-6,-2));
    }
};

struct Form {
    QWidget* content;
    QVBoxLayout* layout;
    QFormLayout* fields=nullptr;
    QHBoxLayout* header=nullptr;
    std::string section;
    QSet<QString>& collapsed;
    std::function<void(const InspectorEdit&)> edit;
    std::function<void(const std::string&,const QColor&)> previewColor;
    const Project& project;

    void configureFields(QWidget* panel) {
        fields=new QFormLayout(panel);
        fields->setContentsMargins(8,5,8,7);
        fields->setLabelAlignment(Qt::AlignLeft|Qt::AlignVCenter);
        fields->setRowWrapPolicy(QFormLayout::WrapLongRows);
        fields->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        fields->setHorizontalSpacing(9);
        fields->setVerticalSpacing(4);
    }

    void summary(const QString& title,QToolButton* lock) {
        auto* box=new QFrame(content);
        box->setObjectName("inspectorSummary");
        configureFields(box);
        auto* heading=new QLabel(title,box);
        heading->setObjectName("inspectorTitle");
        auto* bar=new QWidget(box);
        auto* row=new QHBoxLayout(bar);
        row->setContentsMargins(0,0,0,0);
        row->addWidget(heading,1);
        row->addWidget(lock);
        fields->addRow(bar);
        layout->addWidget(box);
    }

    void group(const QString& title,const QString& id,std::string name={},std::function<void()> remove={}) {
        auto* box=new QFrame(content);
        box->setObjectName("inspectorCard");
        auto* rows=new QVBoxLayout(box);
        rows->setContentsMargins(2,2,2,2);
        rows->setSpacing(0);
        auto* bar=new QWidget(box);
        bar->setObjectName("inspectorSectionHeader");
        header=new QHBoxLayout(bar);
        header->setContentsMargins(2,0,3,0);
        header->setSpacing(3);
        auto* toggle=new InspectorDisclosure(title,id,bar);
        toggle->setObjectName("inspectorSection."+id);
        toggle->setChecked(!collapsed.contains(id));
        header->addWidget(toggle,1);
        if (remove) {
            auto* more=new QPushButton(QStringLiteral("⋯"),bar);
            more->setObjectName("inspectorComponentMenu."+id);
            more->setProperty("inspectorRole","sectionMenu");
            more->setAccessibleName(QObject::tr("Действия компонента %1").arg(title));
            more->setFixedWidth(25);
            header->addWidget(more);
            QObject::connect(more,&QPushButton::clicked,more,[more,remove=std::move(remove)]{
                QMenu menu(more);
                menu.addAction(QObject::tr("Удалить компонент"),&menu,remove);
                menu.exec(more->mapToGlobal(QPoint(0,more->height())));
            });
        }
        auto* panel=new QWidget(box);
        configureFields(panel);
        rows->addWidget(bar);
        rows->addWidget(panel);
        panel->setVisible(toggle->isChecked());
        auto* state=&collapsed;
        QObject::connect(toggle,&QPushButton::toggled,panel,[panel,state,id](bool expanded){
            panel->setVisible(expanded);
            if (expanded) state->remove(id);
            else state->insert(id);
        });
        layout->addWidget(box);
        section=std::move(name);
    }

    void row(const QString& label,QWidget* field) {
        auto* title=new QLabel(label,content);
        title->setProperty("inspectorLabel",true);
        title->setBuddy(field);
        fields->addRow(title,field);
    }

    auto submit(const std::string& key) const {
        return [edit=edit,section=section,key](const Json& value){ edit({section,key,value}); };
    }

    void reference(const QString& label,const std::string& key,const QString& scene,const QString& current,
                   std::vector<ObjectReferenceChoice> choices) {
        const auto commit=submit(key);
        const auto name=string("inspector."+section+"."+key);
        auto* field=objectReferenceField(name,label,scene,current,std::move(choices),
            [commit](const QString& id){commit(id.toStdString());},content);
        fields->addRow(new QLabel(label,content),field);
    }

    enum class InputKind { Text, Asset, Script, Color, AlphaColor };

    void text(const QString& label,const std::string& key,const std::optional<std::string>& value,
              InputKind kind=InputKind::Text) {
        const bool asset=kind==InputKind::Asset || kind==InputKind::Script;
        auto* input=new QLineEdit(content);
        input->setObjectName(string("inspector."+section+"."+key));
        input->setAccessibleName(label);
        input->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        if (value) {
            input->setText(string(*value));
            input->setToolTip(string(*value));
            if (!asset) input->setCursorPosition(0);
        } else input->setPlaceholderText(QObject::tr("Разные значения"));
        const auto commit=submit(key);
        QObject::connect(input,&QLineEdit::editingFinished,input,[input,commit]{
            if (input->isModified()) commit(input->text().toStdString());
        });
        if (kind==InputKind::Text) { row(label,input); return; }
        auto* controls=new QWidget(content);
        auto* box=new QHBoxLayout(controls);
        box->setContentsMargins(0,0,0,0);
        box->setSpacing(4);
        auto* pick=new QPushButton(asset?QStringLiteral("…"):QString{},controls);
        pick->setFixedWidth(27);
        box->addWidget(input,1);
        box->addWidget(pick);
        if (asset) {
            pick->setObjectName("inspectorAssetPick");
            pick->setAccessibleName(QObject::tr("Выбрать файл"));
            pick->setToolTip(pick->accessibleName());
            QObject::connect(pick,&QPushButton::clicked,pick,[pick,root=project.root(),kind,key,commit]{
                QFileDialog dialog(pick);
                dialog.setOption(QFileDialog::DontUseNativeDialog);
                dialog.setWindowTitle(QObject::tr("Ассет проекта"));
                const bool script=kind==InputKind::Script;
                const auto scripts=root/scriptAssetsDirectory;
                dialog.setDirectory(pathString(script && fs::is_directory(scripts)?scripts:root/"Assets"));
                if (script) dialog.setNameFilter(QObject::tr("Скрипты Lua (*.lua)"));
                if (key=="mapFile") dialog.setNameFilter(QObject::tr("Карты C-Novel (*.map)"));
                if (key=="cast") dialog.setNameFilter(QObject::tr("Файлы персонажей (*.novel-cast.json)"));
                dialog.setFileMode(QFileDialog::ExistingFile);
                dialog.setAcceptMode(QFileDialog::AcceptOpen);
                styleInspector(dialog);
                if (dialog.exec()!=QDialog::Accepted || dialog.selectedFiles().isEmpty()) return;
                commit(fs::path(dialog.selectedFiles().front().toStdU16String()).lexically_relative(root).generic_string());
            });
        } else {
            const QColor current(input->text());
            pick->setAccessibleName(QObject::tr("Выбрать цвет"));
            pick->setToolTip(pick->accessibleName());
            pick->setObjectName("inspectorColor");
            if (current.isValid()) {
                pick->setStyleSheet(QString("QPushButton#inspectorColor { background-color: %1; }").arg(current.name()));
            }
            QObject::connect(pick,&QPushButton::clicked,pick,[pick,commit,current,kind,key,preview=previewColor]{
                QColorDialog dialog(pick->window());
                dialog.setOption(QColorDialog::DontUseNativeDialog);
                dialog.setOption(QColorDialog::ShowAlphaChannel,kind==InputKind::AlphaColor);
                dialog.setCurrentColor(current.isValid()?current:QColor(Qt::white));
                dialog.setWindowTitle(QObject::tr("Цвет"));
                styleInspector(dialog);
                QObject::connect(&dialog,&QColorDialog::currentColorChanged,&dialog,[preview,key](const QColor& color){
                    preview(key,color);
                });
                const bool accepted=dialog.exec()==QDialog::Accepted;
                preview(key,{});
                const auto color=dialog.selectedColor();
                if (accepted && color.isValid() && (!current.isValid() || color.rgba()!=current.rgba()))
                    commit(color.name(kind==InputKind::AlphaColor?QColor::HexArgb:QColor::HexRgb).toStdString());
            });
        }
        row(label,controls);
    }

    InspectorNumber* numberField(const QString& label,const std::string& key,std::optional<double> value,
                double minimum=-1000000,double maximum=1000000,int decimals=6) {
        auto* input=new InspectorNumber(content);
        input->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        input->setObjectName(string("inspector."+section+"."+key));
        input->setAccessibleName(label);
        input->setButtonSymbols(QAbstractSpinBox::NoButtons);
        input->setRange(minimum,maximum);
        input->setDecimals(decimals);
        input->setKeyboardTracking(false);
        if (value) input->setValue(*value);
        else input->clear();
        const auto modified=std::make_shared<bool>(false);
        if (auto* editor=input->findChild<QLineEdit*>())
            QObject::connect(editor,&QLineEdit::textEdited,input,[modified]{ *modified=true; });
        QObject::connect(input,&QDoubleSpinBox::valueChanged,input,[modified]{ *modified=true; });
        QObject::connect(input,&QDoubleSpinBox::editingFinished,input,
                         [input,modified,initial=input->value(),mixed=!value,commit=submit(key)]{
            if (std::exchange(*modified,false) && !input->text().trimmed().isEmpty() && (mixed || input->value()!=initial))
                commit(input->value());
        });
        return input;
    }

    void number(const QString& label,const std::string& key,std::optional<double> value,
                double minimum=-1000000,double maximum=1000000,int decimals=6) {
        row(label,numberField(label,key,value,minimum,maximum,decimals));
    }

    void axisFields(const QString& label,const char* xKey,const char* yKey,std::optional<double> x,std::optional<double> y,
                    double minimum,double maximum,int decimals,bool enabled=true,const QString& hint={}) {
        auto* controls=new QWidget(content);
        auto* axes=new QHBoxLayout(controls);
        axes->setContentsMargins(0,0,0,0);
        axes->setSpacing(4);
        const auto axis=[&](const char* key,const QString& name,std::optional<double> value){
            auto* title=new QLabel(name,controls);
            title->setProperty("inspectorAxis",name.toLower());
            auto* number=numberField(label+QStringLiteral(" ")+name,key,value,minimum,maximum,decimals);
            number->setMinimumWidth(42);
            title->setBuddy(number);
            axes->addWidget(title);
            axes->addWidget(number,1);
        };
        axis(xKey,QStringLiteral("X"),x);
        axis(yKey,QStringLiteral("Y"),y);
        controls->setEnabled(enabled);
        controls->setToolTip(hint);
        row(label,controls);
    }

    void position(std::optional<double> x,std::optional<double> y) {
        axisFields(QObject::tr("Позиция"),"x","y",x,y,-1000000,1000000,6);
    }

    void flag(const QString& label,const std::string& key,std::optional<bool> value,bool inHeader=false) {
        auto* input=new InspectorCheckBox(content);
        input->setAccessibleName(label);
        input->setObjectName(string("inspector."+section+"."+key));
        input->setTristate(!value);
        input->setCheckState(value?(*value?Qt::Checked:Qt::Unchecked):Qt::PartiallyChecked);
        QObject::connect(input,&QCheckBox::clicked,input,[commit=submit(key)](bool checked){ commit(checked); });
        if (inHeader) {
            input->setToolTip(label);
            header->insertWidget(1,input);
        } else row(label,input);
    }

    QComboBox* choose(const QString& label,const std::string& key,const Choices& choices,const std::optional<Json>& value) {
        auto* input=new InspectorChoice(content);
        input->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        input->setMinimumContentsLength(8);
        input->setObjectName(string("inspector."+section+"."+key));
        input->setAccessibleName(label);
        int selected=-1;
        for (const auto& [title,entry] : choices) {
            input->addItem(title);
            if (value && *value==entry) selected=input->count()-1;
        }
        input->setPlaceholderText(QObject::tr("Выберите значение"));
        input->setCurrentIndex(selected);
        QObject::connect(input,&QComboBox::activated,input,[choices,commit=submit(key)](int index){
            if (index>=0) commit(choices.at(index).second);
        });
        row(label,input);
        return input;
    }

    QPushButton* button(const QString& title,std::function<void()> action) {
        auto* control=new QPushButton(title,content);
        QObject::connect(control,&QPushButton::clicked,control,std::move(action));
        fields->addRow(control);
        return control;
    }
};

template<class T,class Getter>
std::optional<T> common(const std::vector<Json>& nodes,const Getter& get) {
    auto first=get(nodes.front());
    for (const auto& node : nodes)
        if (get(node)!=first) return std::nullopt;
    return first;
}

Choices boolVariables(const Project& project,const Document& document,const Json& current) {
    Choices options{{QObject::tr("Без условия"),nullptr}};
    const auto game=variableDefaults(project.data);
    const auto scene=variableDefaults(document.data);
    for (const auto& [scope,variables] : {std::pair{"game",&game},std::pair{"scene",&scene}})
        for (const auto& [id,value] : variables->items())
            if (value.is_boolean()) options.push_back({string(std::string(scope)+" / "+id),{{"scope",scope},{"name",id}}});
    if (current!=nullptr && std::ranges::none_of(options,[&](const auto& entry){ return entry.second==current; }))
        options.emplace_back(QObject::tr("Отсутствующая переменная"),current);
    return options;
}

void lightForm(Form& form,const Json& light,bool component) {
    const auto number=[&](const QString& name,const char* key,double fallback,double min,double max){
        form.number(name,key,light.value(key,fallback),min,max);
    };
    form.flag(QObject::tr("Light Source включён"),"enabled",light.value("enabled",true),true);
    form.choose(QObject::tr("Форма"),"shape",
                {{QObject::tr("Точка"),"point"},{QObject::tr("Окно"),"window"},{QObject::tr("Конус"),"spot"}},
                light.value("shape",std::string{"point"}));
    form.text(QObject::tr("Цвет"),"color",light.value("color",std::string{"#FFDDA6"}),Form::InputKind::Color);
    if (component) {
        number(QObject::tr("Смещение X"),"offsetX",0,-100000,100000);
        number(QObject::tr("Смещение Y"),"offsetY",0,-100000,100000);
    }
    const auto radius=light.value("radius",100.);
    number(QObject::tr("Радиус X"),"radius",radius,1,4096);
    number(QObject::tr("Радиус Y"),"radius_y",radius,1,4096);
    number(QObject::tr("Интенсивность"),"intensity",1,0,1);
    number(QObject::tr("Мягкость теней"),"softness",2,0,64);
    number(QObject::tr("Рассеивание"),"edge_softness",defaultLightEdgeSoftness,0,100);
    if (light.value("shape",std::string{"point"})=="spot") number(QObject::tr("Угол"),"angle",90,-360,360);
    form.flag(QObject::tr("Отбрасывает тени"),"castsShadows",light.value("castsShadows",true));
    const auto safe=light.value("combatSafe",false);
    form.flag(QObject::tr("Безопасная зона"),"combatSafe",safe);
    if (safe) {
        number(QObject::tr("Ширина зоны, px"),"safeWidth",radius*2,1,8192);
        number(QObject::tr("Высота зоны, px"),"safeHeight",light.value("radius_y",radius)*2,1,8192);
        number(QObject::tr("Смещение зоны X"),"safeOffsetX",0,-100000,100000);
        number(QObject::tr("Смещение зоны Y"),"safeOffsetY",0,-100000,100000);
    }
}
}

InspectorPanel::InspectorPanel(QWidget* parent):QScrollArea(parent) {
    setObjectName("studioInspector");
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    styleInspector(*this);
}

void InspectorPanel::setSelection(const Project* project,const Document* document,bool force) {
    if (project!=project_ || document!=document_) pinned_.clear();
    if (document && !pinned_.empty()) {
        std::erase_if(pinned_,[&](const std::string& id){
            return id!="scene" && !findNode(document->data.at("objects"),id) && !editorFolder(document->data,id);
        });
    }
    std::vector<Json> selected;
    std::vector<std::string> ids;
    if (document) for (const auto& id : pinned_.empty()?document->selection():pinned_) {
        const auto* node=id=="scene"?&document->data:findNode(document->data.at("objects"),id);
        if (!node) if (const auto* folder=editorFolder(document->data,id)) {
            selected.push_back({{"type","EditorFolder"},{"name",folder->at("name")}});
            ids.push_back(id);
            continue;
        }
        if (!node) continue;
        auto fields=Json::object();
        for (const auto& [key,value] : node->items())
            if (key!="children" && key!="objects") fields[key]=value;
        fields["editorHidden"]=document->editorHidden.contains(id);
        fields["editorLocked"]=document->editorLocked.contains(id);
        selected.push_back(std::move(fields));
        ids.push_back(id);
    }
    Json snapshot=selected;
    const auto selectedType=selected.size()==1?sceneObjectType(selected.front()):std::string{};
    const auto* owner=project && selected.size()==1?sceneOwner(document->data.at("objects"),ids.front()):nullptr;
    const auto* mechanic=project && selected.size()==1?topDownMechanic(document->data.at("objects"),ids.front()):nullptr;
    const auto* map=selectedType=="Map2D"||selectedType=="TileMap2D"?owner:nullptr;
    const bool canAddTileLayer=owner && sceneObjectType(*owner)=="Map2D";
    const auto* tileSource=map?&mapTileSource(*map):nullptr;
    const auto* detail=project&&selected.size()==1&&ids.front()!="scene"?findNode(document->data.at("objects"),ids.front()):nullptr;
    const auto missing=detail?missingComponentFiles(*project,*detail):std::vector<std::string>{};
    snapshot.push_back(missing);
    if (document && selected.size()==1 && ids.front()=="scene") {
        snapshot.push_back(document->path.generic_string());
        const auto appendScreenTargets=[&](auto& self,const Json& nodes)->void {
            for (const auto& candidate:nodes) {
                const auto type=sceneObjectType(candidate);
                if (hasCameraComponent(candidate) || type=="Interface" || type=="VisualNovel" ||
                    type=="TopDownMechanic" || type=="Map2D")
                    snapshot.push_back({candidate.at("id"),type,objectEditorName(candidate),candidate.value("enabled",true),
                        candidate.value("asset",std::string{}),candidate.value("viewCanvas",std::string{}),
                        candidate.value("mainCamera",std::string{}),candidate.value("canvas",Json::object())});
                if (candidate.contains("children")) self(self,candidate.at("children"));
            }
        };
        appendScreenTargets(appendScreenTargets,document->data.at("objects"));
    }
    if (tileSource) snapshot.push_back({tileSource->at("id"),tileSource->value("asset",std::string{})});
    if (mechanic) {
        snapshot.push_back(mechanic->value("tileSize",Json(nullptr)));
        if (const auto* childMap=mechanicMember(*mechanic,"Map2D")) {
            const auto& source=mapTileSource(*childMap);
            const auto grid=source.find("tileGrid");
            snapshot.push_back({source.value("asset",std::string{}),childMap->value("tileSize",Json(nullptr)),
                grid==source.end()?0:grid->value("tilewidth",grid->value("tileSize",0)),
                grid==source.end()?0:grid->value("tileheight",0),
                source.value("roomLayout",Json::object()).value("cellSize",0)});
        }
    }
    const auto referenceChoices=[&](const Json& roots,const auto& accepts) {
        std::vector<ObjectReferenceChoice> result;
        auto choices=Json::array();
        const auto visit=[&](auto& self,const Json& nodes,const QString& parent)->void {
            for (const auto& candidate:nodes) {
                const bool accepted=accepts(candidate);
                const bool hasChildren=candidate.contains("children") && !candidate.at("children").empty();
                if (!accepted && !hasChildren) continue;
                const auto name=parent+string(objectEditorName(candidate));
                if (accepted) {
                    result.push_back({string(candidate.at("id")),name});
                    choices.push_back({name.toStdString(),candidate.at("id")});
                }
                if (hasChildren) self(self,candidate.at("children"),name+QStringLiteral(" / "));
            }
        };
        visit(visit,roots,{});
        snapshot.push_back(std::move(choices));
        return result;
    };
    std::vector<ObjectReferenceChoice> cameras,followTargets;
    if (mechanic && selectedType=="TopDownMechanic") {
        const auto& roots=document->data.at("objects");
        if (mechanic->contains("children"))
            cameras=referenceChoices(mechanic->at("children"),hasCameraComponent);
        auto borrowed=referenceChoices(roots,[&](const Json& candidate){
            return hasCameraComponent(candidate) &&
                !topDownMechanic(roots,candidate.at("id").get_ref<const std::string&>()) &&
                canUseMechanicMainCamera(roots,*mechanic,candidate);
        });
        cameras.insert(cameras.end(),borrowed.begin(),borrowed.end());
    }
    if (detail && detail->contains("followObject")) {
        const auto& roots=document->data.at("objects");
        if (mechanic) {
            followTargets=referenceChoices(mechanic->at("children"),[&](const Json& target){
                return target.at("id")!=detail->at("id") && hasCameraTargetPosition(target);
            });
        } else {
            followTargets=referenceChoices(roots,[&](const Json& target){return canFollowObject(roots,*detail,target);});
        }
    }
    if (project) snapshot.push_back(project->data.value("variables",Json::object()));
    if (document) snapshot.push_back(document->data.value("variables",Json::object()));
    if (!force && project_==project && document_==document && snapshot_==snapshot) return;
    QString fieldWithFocus;
    for (auto* focus=QApplication::focusWidget();focus && isAncestorOf(focus);focus=focus->parentWidget()) {
        if (focus->objectName().startsWith("inspector.")) { fieldWithFocus=focus->objectName(); break; }
    }
    const int scroll=verticalScrollBar()->value();
    const auto sameDocument=document==document_;
    project_=project;
    document_=document;
    snapshot_=std::move(snapshot);
    const auto generation=++generation_;
    if (auto* previous=takeWidget()) { previous->hide(); previous->deleteLater(); }
    auto* body=new QWidget(this);
    body->setObjectName("inspectorBody");
    auto* layout=new QVBoxLayout(body);
    layout->setContentsMargins(6,6,6,6);
    layout->setSpacing(5);
    setWidget(body);
    if (!project || !document || selected.empty()) {
        layout->addWidget(new QLabel(tr("Откройте сцену"),body));
        layout->addStretch();
        return;
    }
    const auto& node=selected.front();
    const auto type=sceneObjectType(node);
    const bool tileObject=isTileObject(node);
    const bool multiple=selected.size()>1;
    const bool root=ids.front()=="scene";
    const auto send=[this,ids,generation](const InspectorEdit& change){
        if (generation_==generation && onEdit) onEdit(ids,change);
    };
    const auto preview=[this,ids,generation](const std::string& field,const QColor& color){
        if (onColorPreview && (!color.isValid() || generation_==generation)) onColorPreview(ids,field,color);
    };
    Form form{.content=body,.layout=layout,.section={},.collapsed=collapsedSections_,.edit=send,.previewColor=preview,.project=*project};
    const bool componentObject=node.value("type","")=="Object" &&
        (node.contains("camera") || node.contains("player") || node.contains("mapItems"));
    const bool versionTwo=document->data.at("schema")==sceneSchemaVersion;
    const auto kind=versionTwo && !root && node.contains("type")?sceneObjectKind(node):SceneObjectKind::SceneObject;
    const auto title=versionTwo && node.value("type",std::string{})=="Object"?
        (kind==SceneObjectKind::WorldObject?QStringLiteral("World Object"):QStringLiteral("Scene Object")):
        versionTwo && type=="Interface"?QStringLiteral("Canvas Object"):
        componentObject?QStringLiteral("Object"):
        type=="TopDownMechanic"?QStringLiteral("Top Down Mechanic"):type=="MapItems"?QStringLiteral("Map Items"):
        type=="Map2D"?QStringLiteral("Map 2D"):type=="TileMap2D"?QStringLiteral("Tile Map 2D"):
        type=="Interface"?QStringLiteral("Canvas"):
        type=="EditorFolder"?tr("Папка редактора"):string(type);
    auto* lock=new QToolButton(body);
    lock->setObjectName("inspectorLock");
    lock->setCheckable(true);
    lock->setChecked(!pinned_.empty());
    lock->setIcon(inspectorLockIcon(lock->isChecked()));
    lock->setToolTip(lock->isChecked()?tr("Открепить Инспектор"):tr("Закрепить выделенные объекты в Инспекторе"));
    lock->setAccessibleName(lock->toolTip());
    lock->setFixedWidth(27);
    connect(lock,&QToolButton::toggled,lock,[this,ids](bool checked){
        pinned_=checked?ids:std::vector<std::string>{};
        setSelection(project_,document_,true);
        if (onLockChanged) onLockChanged();
    });
    form.summary(multiple?tr("Выбрано объектов · %1").arg(selected.size()):root?QStringLiteral("Scene"):title,lock);
    const auto scenePath=pathString(document->path);
    form.text(tr("Название"),"name",common<std::string>(selected,[](const auto& item){ return objectEditorName(item); }));
    if (std::ranges::any_of(selected,[](const Json& item){ return item.value("type","")=="EditorFolder"; })) {
        layout->addStretch();
        return;
    }
    if (type!="TileMap2D" || isTileLayerObject(node)) {
        form.flag(tr("Активен"),"enabled",common<bool>(selected,[](const auto& item){ return item.value("enabled",true); }));
        const Choices choices{{tr("Без иконки"),""},{tr("Круг"),"circle"},{tr("Квадрат"),"square"},{tr("Ромб"),"diamond"},
            {tr("Треугольник"),"triangle"},{tr("Метка"),"pin"},{tr("Флаг"),"flag"},{tr("Крест"),"cross"},{tr("Звезда"),"star"},
            {tr("Камера"),"camera"}};
        auto* icons=form.choose(tr("Иконка гизмо"),"editorIcon",choices,common<std::string>(selected,objectGizmo));
        for (int i=1;i<icons->count();++i) icons->setItemIcon(i,gizmoIcon(choices[i].second.get_ref<const std::string&>()));
    }
    const auto gridFields=[&](const Json& settings,const Json* source){
        form.text(tr("Цвет сетки"),"gridColor",settings.value("gridColor",std::string{"#37A0AAB6"}),Form::InputKind::AlphaColor);
        form.number(tr("Толщина сетки, px"),"gridWidth",settings.value("gridWidth",1.),0,8,2);
        Choices sizes{{tr("Из карты"),nullptr}};
        for (int size=minTileSizeOverride;size<=maxTileSize;++size)
            sizes.emplace_back(QStringLiteral("%1 × %1").arg(size),size);
        auto* grid=form.choose(tr("Размер тайла"),"tileSize",sizes,settings.value("tileSize",Json(nullptr)));
        if (source && source->contains("roomLayout")) try {
            const auto supported=readJson(project->asset(source->at("asset"))).at("cellSizes");
            auto* choices=qobject_cast<QStandardItemModel*>(grid->model());
            for (int i=1;i<grid->count();++i)
                if (std::ranges::find(supported,sizes.at(i).second)==supported.end()) {
                    choices->item(i)->setEnabled(false);
                    choices->item(i)->setToolTip(tr("Размер не поддерживается этим набором комнат"));
                }
        } catch (const std::exception&) {}
    };
    const auto inheritedGrid=[&]{
        auto labelText=tr("Из карты · Top Down Mechanic");
        try {
            auto pixels=MapTilePixels{16,16};
            if (mechanic->contains("tileSize")) {
                const auto size=readTileSize(mechanic->at("tileSize"));
                pixels={size,size};
            } else if (const auto* child=mechanicMember(*mechanic,"Map2D")) pixels=mapTilePixels(*project,*child);
            labelText=tr("%1 × %2 px · Top Down Mechanic").arg(pixels.width).arg(pixels.height);
        } catch (const std::exception&) {}
        auto* label=new QLabel(labelText,body);
        label->setWordWrap(true);
        form.row(tr("Сетка"),label);
    };
    if (root) {
        auto* file=new QLabel(pathString(document->path.lexically_relative(project->root())),body);
        file->setTextFormat(Qt::PlainText);
        file->setWordWrap(true);
        file->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form.row(tr("Файл сцены"),file);
        if (!multiple) form.button(tr("Показать центр"),[this]{
            if (onShowSceneOrigin) onShowSceneOrigin();
        })->setObjectName("showSceneOrigin");
        form.button(tr("Сохранить сцену как…"),[this]{ if (onStoreComponent) onStoreComponent("scene"); })->setObjectName("storeComponentAs");
    } else if (type=="Interface" && !multiple) {
        form.text(tr("Файл интерфейса"),"asset",node.value("asset",std::string{}),Form::InputKind::Asset);
        form.button(tr("Сохранить Canvas как…"),[this,id=ids.front()]{ if (onStoreComponent) onStoreComponent(id); })->setObjectName("storeComponentAs");
    } else if (type=="TopDownMechanic" && !multiple) {
        const auto* main=mechanic?mechanicMainCamera(document->data.at("objects"),*mechanic):nullptr;
        form.reference(QStringLiteral("Main Camera"),"mainCamera",scenePath,
            string(node.value("mainCamera",main?main->at("id").get<std::string>():std::string{})),std::move(cameras));
        std::optional<double> x,y;
        const auto* source=owner?&mapTileSource(*owner):nullptr;
        const bool room=source && source->contains("roomLayout");
        if (owner) try {
            const auto size=mapGridSize(*project,*owner);
            x=size.columns;
            y=size.rows;
        } catch (const std::exception&) {}
        form.axisFields(tr("Размеры карты"),"mapWidth","mapHeight",x,y,1,room?roomPlanLimit:maxMapCellsPerAxis,0,
            x.has_value(),room?tr("Размер области пола в клетках"):tr("Ширина и высота карты в клетках"));
        gridFields(node,source);
        if (mechanic && !mechanicMember(*mechanic,"Map2D"))
            form.text(tr("Подключить карту"),"mapFile",std::string{},Form::InputKind::Asset);
    } else if (type=="MapItems" && mechanic && !node.contains("mapItems")) {
        inheritedGrid();
    } else if (type=="Map2D" && tileSource) {
        const auto colorKind=Form::InputKind::AlphaColor;
        std::string background="#FF000000";
        if (!tileSource->contains("roomLayout")) try {
            const auto file=tileSource->contains("tileGrid")?tileSource->at("tileGrid"):readJson(project->asset(tileSource->at("asset")));
            if (file.contains("tileSize") && !file.contains("tilewidth")) background=file.value("floor",std::string{"#403232"});
        } catch (const std::exception&) {}
        form.text(tr("Цвет фона"),"backgroundColor",node.value("backgroundColor",background),colorKind);
        if (mechanic) inheritedGrid();
        else gridFields(node,tileSource);
        form.text(tr("Файл карты"),"mapFile",node.value("mapFile",std::string{}),Form::InputKind::Asset);
        form.flag(tr("Освещение 2D"),"lighting",node.value("lighting",true));
        form.button(tr("Точки появления…"),[this,points=node.value("spawnPoints",Json::object()),commit=form.submit("spawnPoints")]{
            if (const auto updated=editSpawnPoints(this,points)) commit(*updated);
        })->setObjectName("editMapSpawnPoints");
    }
    if (const auto storage=node.value("storageAsset",std::string{});!storage.empty()) {
        auto* file=new QLabel(string(storage),body);
        file->setTextFormat(Qt::PlainText);
        file->setWordWrap(true);
        file->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form.row(tr("Файл компонента"),file);
    }
    if (!multiple && type=="Object" && detail && detail->value("children",Json::array()).empty() &&
        !detail->contains("health") && !detail->contains("itemPickup") && !detail->contains("spawner")) {
        form.group(tr("Состояния объекта"),"states","states");
        auto value=Json::object();
        if (node.contains("states")) value["states"]=node.at("states");
        if (node.contains("state")) value["state"]=node.at("state");
        if (node.contains("states")) try {
            const auto game=variableDefaults(project->data);
            const auto scene=variableDefaults(document->data);
            form.row(tr("Начальное состояние"),new QLabel(string(readInitialObjectState(*detail,&game,&scene)),body));
        } catch (const std::exception& error) {
            form.row(tr("Состояния"),new QLabel(studioDiagnostic(error.what()),body));
        }
        int stateTileSize=16;
        if (owner && sceneObjectType(*owner)=="Map2D") try {
            stateTileSize=mapTilePixels(*project,*owner).width;
        } catch (const std::exception&) {}
        if (mechanic && mechanic->contains("tileSize")) stateTileSize=readTileSize(mechanic->at("tileSize"));
        form.button(tr("Редактировать состояния…"),[this,value,object=*detail,project,stateTileSize,submit=form.submit("definition")] {
            QDialog dialog(this);
            dialog.setWindowTitle(tr("Состояния объекта"));
            dialog.resize(520,360);
            QVBoxLayout layout(&dialog);
            QPlainTextEdit json(&dialog);
            json.setPlainText(string((value.empty()?Json{{"state","default"},{"states",Json::array({{{"id","default"}}})}}:value).dump(2)));
            layout.addWidget(&json);
            QFormLayout alignment;
            layout.addLayout(&alignment);
            QComboBox choices(&dialog);
            choices.setObjectName("stateSpriteChoice");
            alignment.addRow(tr("Состояние для предпросмотра"),&choices);
            const std::array fields{"anchorX","anchorY","offsetX","offsetY"};
            std::array<QLineEdit*,4> inputs{};
            for (std::size_t index=0;index<fields.size();++index) {
                auto* input=new QLineEdit(&dialog);
                input->setObjectName("stateSprite."+QString::fromLatin1(fields[index]));
                input->setPlaceholderText(index<2?tr("Авто"):QStringLiteral("0"));
                inputs[index]=input;
                alignment.addRow(QString::fromLatin1(fields[index]),input);
            }
            QLabel preview(&dialog);
            preview.setObjectName("stateSpritePreview");
            preview.setAlignment(Qt::AlignCenter);
            preview.setMinimumHeight(104);
            layout.addWidget(&preview);
            QDialogButtonBox buttons(QDialogButtonBox::Save|QDialogButtonBox::Cancel,&dialog);
            layout.addWidget(&buttons);
            const auto updateFields=[&] {
                preview.clear();
                for (auto* input:inputs) {
                    input->setEnabled(false);
                    input->clear();
                }
                if (choices.currentIndex()<0) return;
                try {
                    const auto edit=Json::parse(json.toPlainText().toStdString());
                    const auto selected=choices.currentText().toStdString();
                    auto candidate=object;
                    candidate["states"]=edit.at("states");
                    for (const auto& state:candidate.at("states")) {
                        if (state.at("id")!=selected || !state.contains("sprite") || !state.at("sprite").is_object()) continue;
                        const auto& sprite=state.at("sprite");
                        for (std::size_t index=0;index<fields.size();++index) {
                            inputs[index]->setEnabled(true);
                            if (sprite.contains(fields[index])) inputs[index]->setText(string(sprite.at(fields[index]).dump()));
                        }
                    }
                    const auto sprites=previewObjectState(*project,candidate,selected,stateTileSize);
                    if (sprites.empty()) {
                        preview.setText(tr("Нет спрайта"));
                        return;
                    }
                    const auto rect=[](SDL_FRect box){ return QRectF(box.x,box.y,box.w,box.h); };
                    const auto activeBounds=rect(sprites.front().bounds);
                    QRectF bounds=activeBounds;
                    for (const auto& state:candidate.at("states"))
                        for (const auto& sprite:previewObjectState(*project,candidate,state.at("id").get_ref<const std::string&>(),stateTileSize))
                            bounds|=rect(sprite.bounds);
                    if (bounds.isEmpty()) return;
                    QPixmap thumbnail(208,104);
                    thumbnail.fill(Qt::transparent);
                    QPainter painter(&thumbnail);
                    const auto scale=std::min(196./bounds.width(),92./bounds.height());
                    painter.translate(QRectF(thumbnail.rect()).center());
                    painter.scale(scale,scale);
                    painter.translate(-bounds.center());
                    for (const auto& sprite:sprites) {
                        auto image=QImage(pathString(sprite.image));
                        if (sprite.source) image=image.copy(rect(*sprite.source).toRect());
                        painter.save();
                        const auto box=rect(sprite.bounds);
                        painter.translate(box.topLeft()+QPointF(sprite.rotationCenter.x,sprite.rotationCenter.y));
                        painter.rotate(sprite.rotation);
                        painter.translate(-sprite.rotationCenter.x,-sprite.rotationCenter.y);
                        painter.translate(sprite.flipX?box.width():0.,sprite.flipY?box.height():0.);
                        painter.scale(sprite.flipX?-1.:1.,sprite.flipY?-1.:1.);
                        painter.drawImage(QRectF(QPointF{},box.size()),image);
                        painter.restore();
                    }
                    painter.end();
                    preview.setPixmap(thumbnail);
                    preview.setToolTip(tr("X %1, Y %2").arg(activeBounds.x()).arg(activeBounds.y()));
                } catch (const std::exception& error) {
                    preview.setText(studioDiagnostic(error.what()));
                }
            };
            const auto updateChoices=[&] {
                const QSignalBlocker blocker(&choices);
                const auto selected=choices.currentText();
                choices.clear();
                try {
                    const auto edit=Json::parse(json.toPlainText().toStdString());
                    for (const auto& state:edit.at("states"))
                        choices.addItem(string(state.at("id").get<std::string>()));
                    const auto current=choices.findText(selected);
                    if (current>=0) choices.setCurrentIndex(current);
                } catch (const std::exception&) {}
                updateFields();
            };
            const auto updateAlignment=[&] {
                auto edit=Json::parse(json.toPlainText().toStdString());
                const auto selected=choices.currentText().toStdString();
                for (auto& state:edit.at("states")) {
                    if (state.at("id")!=selected || !state.contains("sprite") || !state.at("sprite").is_object()) continue;
                    auto& sprite=state.at("sprite");
                    for (std::size_t index=0;index<fields.size();++index) {
                        const auto text=inputs[index]->text().trimmed();
                        if (text.isEmpty()) sprite.erase(fields[index]);
                        else {
                            bool valid=false;
                            const auto number=text.toFloat(&valid);
                            if (!valid || !std::isfinite(number)) throw std::runtime_error(
                                std::string(fields[index])+" must be a finite number");
                            if (!sprite.contains(fields[index]) || sprite.at(fields[index]).get<float>()!=number)
                                sprite[fields[index]]=number;
                        }
                    }
                }
                return edit;
            };
            connect(&json,&QPlainTextEdit::textChanged,&dialog,updateChoices);
            connect(&choices,&QComboBox::currentIndexChanged,&dialog,updateFields);
            for (auto* input:inputs) connect(input,&QLineEdit::editingFinished,&dialog,[&] {
                try {
                    const auto edit=updateAlignment();
                    if (edit!=Json::parse(json.toPlainText().toStdString())) json.setPlainText(string(edit.dump(2)));
                } catch (const std::exception& error) { preview.setText(studioDiagnostic(error.what())); }
            });
            updateChoices();
            connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
            connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&] {
                try {
                    auto edit=Json::parse(json.toPlainText().toStdString());
                    if (!edit.is_object() || (!edit.empty() && !edit.contains("states")))
                        throw std::runtime_error("Укажите states или используйте пустой объект");
                    if (!edit.empty()) {
                        edit=updateAlignment();
                        auto candidate=object;
                        candidate.erase("state");
                        candidate["states"]=edit.at("states");
                        if (edit.contains("state")) candidate["state"]=edit.at("state");
                        readInitialObjectState(candidate);
                    }
                    submit(std::move(edit));
                    dialog.accept();
                } catch (const std::exception& error) {
                    QMessageBox::warning(&dialog,tr("Состояния объекта"),studioDiagnostic(error.what()));
                }
            });
            dialog.exec();
        })->setObjectName("editObjectStates");
    }
    if (!missing.empty()) {
        QStringList paths;
        for (const auto& path:missing) paths.push_back(string(path));
        auto* warning=new QLabel(tr("По указанным путям нет файлов\n%1").arg(paths.join(u'\n')),body);
        warning->setObjectName("inspectorMissingFiles");
        warning->setTextFormat(Qt::PlainText);
        warning->setWordWrap(true);
        warning->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form.fields->addRow(warning);
    }
    if (tileSource) {
        form.group(QStringLiteral("Auto Editor"),"autoEditor");
        auto* intro=new QLabel(tr("Начните с создания тайлового фона. Отметьте область пола в визуальном редакторе, "
                                  "и он автоматически дорисует стены и декор."),body);
        intro->setTextFormat(Qt::PlainText);
        intro->setWordWrap(true);
        form.fields->addRow(intro);
        form.button(tr("Визуальный редактор"),[this,id=ids.front()]{
            if (onOpenVisualMap) onOpenVisualMap(id);
        })->setObjectName("openVisualMapEditor");
    }
    if (!root && type!="TileMap2D" && !tileObject && type!="Interface" && type!="Map2D" &&
        type!="TopDownMechanic" && type!="MapItems") {
        if (std::ranges::all_of(selected,[](const auto& item){
                return sceneObjectType(item)=="Trigger" || item.contains("on_interaction") || item.contains("on_enter");
            }))
            form.text(tr("Подпись взаимодействия"),"label",common<std::string>(selected,[](const auto& item){
                return item.value("label",item.value("name",std::string{}));
            }));
        const auto metadata=objectMetadata(project->data);
        Choices tags{{tr("Без тега"),""}},layers;
        for (const auto& tag : metadata.tags)
            if (!tag.empty()) tags.emplace_back(string(tag),tag);
        for (int i=0;i<layerCount;++i)
            if (!metadata.layers[i].empty()) layers.emplace_back(string(metadata.layers[i]),i);
        const auto tag=common<std::string>(selected,objectTag);
        const auto layer=common<int>(selected,objectLayer);
        if (tag && !tag->empty() && std::ranges::find(metadata.tags,*tag)==metadata.tags.end())
            tags.emplace_back(string(*tag),*tag);
        if (layer && metadata.layers.at(*layer).empty()) layers.emplace_back(QString::number(*layer),*layer);
        form.choose(tr("Тег"),"tag",tags,tag?std::optional<Json>{*tag}:std::nullopt);
        form.choose(tr("Слой"),"layer",layers,layer?std::optional<Json>{*layer}:std::nullopt);
    }

    const bool positioned=std::ranges::all_of(selected,[](const auto& item) {
        return (item.contains("x") && item.contains("y")) || hasCameraComponent(item);
    });
    if (positioned) {
        form.group(tr("Transform"),"transform","transform");
        form.position(common<double>(selected,[](const auto& item){
                          return item.value("x",componentSettings(item,"camera").value("width",480.)/2.);
                      }),
                      common<double>(selected,[](const auto& item){
                          return item.value("y",componentSettings(item,"camera").value("height",270.)/2.);
                      }));
        if (findMap2D(document->data.at("objects")))
            form.flag(tr("Привязать к сетке"),"snapToGrid",common<bool>(selected,snapsToGrid));
        form.group(tr("В редакторе"),"editor","editor");
        form.flag(tr("Скрыт"),"hidden",common<bool>(selected,[](const auto& item){return item.value("editorHidden",false);}));
        form.flag(tr("Заблокирован"),"locked",common<bool>(selected,[](const auto& item){return item.value("editorLocked",false);}));
    }
    if (root) {
        form.group(QStringLiteral("Game Screen"),"gameScreen");
        try {
            const auto& scene=document->data;
            const auto& objects=scene.at("objects");
            const auto authored=readGameScreen(scene);
            const auto screen=authored?*authored:inheritedGameScreen(*project,scene,sceneMap(scene));
            const auto commit=[send](const GameScreen& updated){ send({"gameScreen","",writeGameScreen(updated)}); };
            auto* description=new QLabel(authored?tr("Камеры перекрывают нижние слои в своих областях экрана."):
                tr("Унаследованный экран. Правка закрепит порядок слоёв. В кадре останутся перечисленные камеры и Canvas."),body);
            description->setWordWrap(true);
            form.row({},description);

            for (std::size_t row=0;row<screen.layers.size();++row) {
                const auto& layer=screen.layers[row];
                const auto* target=findNode(objects,layer.object);
                auto* controls=new QWidget(body);
                auto* buttons=new QHBoxLayout(controls);
                buttons->setContentsMargins(0,0,0,0);
                buttons->setSpacing(3);
                auto* locate=new QPushButton(target?string(objectEditorName(*target)):string(layer.object),controls);
                locate->setObjectName(QStringLiteral("gameScreenLayer.%1").arg(row));
                locate->setToolTip(tr("Выбрать в иерархии"));
                locate->setIcon(style()->standardIcon(layer.kind==ScreenLayerKind::Camera?
                    QStyle::SP_ComputerIcon:QStyle::SP_FileDialogContentsView));
                locate->setEnabled(target!=nullptr);
                connect(locate,&QPushButton::clicked,locate,[this,id=layer.object]{
                    if (onSelectSceneObject) onSelectSceneObject(id);
                });
                buttons->addWidget(locate,1);
                const auto action=[&](const QString& name,const QString& icon,const QString& help,bool enabled,auto change) {
                    auto* button=new QToolButton(controls);
                    button->setObjectName(name+QStringLiteral(".%1").arg(row));
                    button->setText(icon);
                    button->setToolTip(help);
                    button->setAccessibleName(help);
                    button->setFocusPolicy(Qt::StrongFocus);
                    button->setEnabled(enabled);
                    connect(button,&QToolButton::clicked,button,[updated=screen,commit,change]() mutable {
                        change(updated.layers);
                        commit(updated);
                    });
                    buttons->addWidget(button);
                };
                action("gameScreenUp","↑",tr("Переместить слой вверх"),row>0,[row](auto& layers){
                    std::swap(layers[row],layers[row-1]);
                });
                action("gameScreenDown","↓",tr("Переместить слой вниз"),row+1<screen.layers.size(),[row](auto& layers){
                    std::swap(layers[row],layers[row+1]);
                });
                action("gameScreenRemove","×",tr("Удалить слой"),true,[row](auto& layers){
                    const auto removed=layers.at(row).object;
                    layers.erase(layers.begin()+row);
                    for (auto& entry:layers) if (entry.targetCamera==removed) entry.targetCamera.clear();
                });
                form.row(layer.kind==ScreenLayerKind::Camera?tr("Камера"):QStringLiteral("Canvas"),controls);
                if (layer.kind==ScreenLayerKind::Camera) {
                    auto* region=new QWidget(body);
                    auto* rectangle=new QHBoxLayout(region);
                    rectangle->setContentsMargins(0,0,0,0);
                    rectangle->setSpacing(3);
                    const auto viewport=layer.viewport.value_or(fullScreenViewport);
                    const QStringList labels={tr("X"),tr("Y"),tr("Ширина"),tr("Высота")};
                    for (int coordinate=0;coordinate<4;++coordinate) {
                        auto* field=new QDoubleSpinBox(region);
                        field->setObjectName(QStringLiteral("gameScreenViewport.%1.%2").arg(row).arg(coordinate));
                        field->setAccessibleName(labels.at(coordinate));
                        field->setToolTip(labels.at(coordinate));
                        field->setDecimals(1);
                        field->setRange(coordinate<2?0.:0.1,100.);
                        field->setValue(viewport.at(coordinate)*100.);
                        field->setSuffix("%");
                        field->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
                        rectangle->addWidget(field,1);
                        connect(field,&QDoubleSpinBox::editingFinished,field,[field,commit,updated=screen,viewport,row,coordinate]() mutable {
                            const auto value=static_cast<float>(field->value()/100.);
                            if (std::abs(value-viewport.at(coordinate))<.0001f) return;
                            auto area=viewport;
                            area.at(coordinate)=value;
                            updated.layers.at(row).viewport=area;
                            commit(updated);
                        });
                    }
                    form.row(tr("Область камеры"),region);
                } else if (screen.camera()) {
                    auto* output=new QComboBox(body);
                    output->setObjectName(QStringLiteral("gameScreenCanvasCamera.%1").arg(row));
                    output->setAccessibleName(tr("Область Canvas"));
                    output->addItem(tr("Весь экран"),QString{});
                    for (const auto& entry:screen.layers) if (entry.kind==ScreenLayerKind::Camera) {
                        const auto* camera=findNode(objects,entry.object);
                        output->addItem(string(camera?objectEditorName(*camera):entry.object),string(entry.object));
                    }
                    output->setCurrentIndex(output->findData(string(layer.targetCamera)));
                    connect(output,&QComboBox::activated,output,[output,commit,updated=screen,row](int index) mutable {
                        updated.layers.at(row).targetCamera=output->itemData(index).toString().toStdString();
                        commit(updated);
                    });
                    form.row(tr("Область Canvas"),output);
                }
            }

            std::vector<ObjectReferenceChoice> choices;
            const auto collect=[&](auto& self,const Json& nodes)->void {
                for (const auto& target:nodes) {
                    const auto& id=target.at("id").get_ref<const std::string&>();
                    const auto camera=hasCameraComponent(target);
                    if ((camera || sceneObjectType(target)=="Interface") &&
                        std::ranges::find(screen.layers,id,&ScreenLayer::object)==screen.layers.end()) {
                        try {
                            validateGameScreen(*project,scene,{{{camera?ScreenLayerKind::Camera:ScreenLayerKind::Canvas,id}}});
                            const auto role=camera?tr("Камера"):QStringLiteral("Canvas");
                            choices.push_back({string(id),role+QStringLiteral(" · ")+string(objectEditorName(target))});
                        } catch (const std::exception&) { }
                    }
                    if (target.contains("children")) self(self,target.at("children"));
                }
            };
            collect(collect,objects);
            {
                const auto add=[commit,screen,document](const QString& selected) mutable {
                    auto updated=screen;
                    const auto id=selected.toStdString();
                    const auto* target=findNode(document->data.at("objects"),id);
                    if (!target) return;
                    if (hasCameraComponent(*target)) {
                        if (updated.camera()) updated.layers.push_back({ScreenLayerKind::Camera,id,ScreenViewport{.68f,.04f,.28f,.28f}});
                        else updated.layers.insert(updated.layers.begin(),{ScreenLayerKind::Camera,id});
                    } else updated.layers.push_back({ScreenLayerKind::Canvas,id});
                    commit(updated);
                };
                auto* field=objectReferenceField("gameScreenAdd",tr("Камера или Canvas"),scenePath,{},std::move(choices),add,body,
                    tr("Выберите камеру или RPG Canvas версии 2, которого ещё нет в списке."));
                form.row(tr("Добавить слой"),field);
            }
            if (authored) form.button(tr("Восстановить унаследованный экран"),[send]{ send({"gameScreen","",nullptr}); })
                ->setObjectName("gameScreenReset");
        } catch (const std::exception& error) {
            auto* message=new QLabel(studioDiagnostic(error.what()),body);
            message->setWordWrap(true);
            form.row({},message);
            form.button(tr("Восстановить унаследованный экран"),[send]{ send({"gameScreen","",nullptr}); })
                ->setObjectName("gameScreenReset");
        }
        const auto music=node.value("music",Json::object());
        const auto musicMode=music.value("mode",std::string{"continue"});
        form.group(tr("Музыка сцены"),"music","music");
        form.choose(tr("При входе"),"mode",{{tr("Продолжить"),"continue"},{tr("Сменить"),"replace"},
                    {tr("Остановить"),"stop"}},musicMode);
        if (musicMode!="stop")
            form.text(musicMode=="continue"?tr("Трек при запуске сцены"):tr("Трек (WAV, OGG, FLAC)"),"asset",
                      music.value("asset",std::string{}),Form::InputKind::Asset);
        form.number(tr("Переход, сек"),"fadeSeconds",music.value("fadeSeconds",1.),0,maxMusicFadeSeconds,2);
        form.group(tr("Корни сцены"),"sceneRoots");
        form.button(tr("Добавить Top Down Mechanic"),[this]{ if (onAddSceneRoot) onAddSceneRoot(false); })
            ->setObjectName("addInspectorTopDownMechanic");
        form.button(tr("Добавить Canvas"),[this]{ if (onAddSceneRoot) onAddSceneRoot(true); })
            ->setObjectName("addInspectorCanvas");
        Choices choices{{tr("Первая активная карта"),""}};
        const auto addMaps=[&](auto& self,const Json& nodes)->void {
            for (const auto& item : nodes) {
                if (!item.value("enabled",true)) continue;
                if (item.value("type","")=="Map2D" && (item.contains("mapFile") || !mapTileSource(item).value("asset","").empty()))
                    choices.emplace_back(string(objectEditorName(item)),item.at("id"));
                if (item.contains("children")) self(self,item.at("children"));
            }
        };
        addMaps(addMaps,document->data.at("objects"));
        if (choices.size()>1) {
            form.group(tr("Сцена"),"");
            form.choose(tr("Стартовая карта"),"defaultMap",choices,node.value("defaultMap",std::string{}));
        }
    }
    if (multiple || root) {
        for (auto* editor : body->findChildren<QLineEdit*>()) editor->installEventFilter(this);
        layout->addStretch();
        return;
    }

    const auto component=[&](const QString& title,const char* key) {
        form.group(title,QString::fromLatin1(key),key,[send,key]{ send({"component",key,nullptr}); });
    };
    if (node.contains("camera")) {
        const auto& camera=node.at("camera");
        component(QStringLiteral("Camera"),"camera");
        form.number(tr("Ширина"),"width",camera.value("width",480.),64,4096,0);
        form.number(tr("Высота"),"height",camera.value("height",270.),64,4096,0);
    }
    if (node.contains("followObject")) {
        const auto& follow=node.at("followObject");
        component(QStringLiteral("Follow Object"),"followObject");
        form.flag(tr("Включён"),"enabled",follow.value("enabled",true));
        form.reference(tr("Объект"),"target",scenePath,string(follow.value("target",std::string{})),std::move(followTargets));
    }
    if (const auto scanlines=readCrtScanlines(node)) {
        component(QStringLiteral("CRT Scanlines"),"crtScanlines");
        form.flag(tr("Включён"),"enabled",scanlines->enabled);
        form.number(tr("Шаг полос, px"),"pitch",scanlines->pitch,2,80,2);
        form.number(tr("Толщина, px"),"thickness",scanlines->thickness,.5,scanlines->pitch,2);
        form.number(tr("Непрозрачность, %"),"opacity",scanlines->opacity,0,100,2);
        form.number(tr("Мягкость краёв, px"),"softness",scanlines->softness,0,scanlines->thickness/2.,3);
        form.number(tr("Смещение, px"),"offset",scanlines->offset,0,scanlines->pitch-.5,2);
    }
    if (node.contains("player")) {
        component(QStringLiteral("Player"),"player");
        const auto& player=node.at("player");
        form.choose(tr("Направление"),"orientation",{{tr("Вперёд"),"front"},{tr("Влево"),"left"},{tr("Вправо"),"right"}},
            player.value("orientation",std::string{"front"}));
    }
    const auto sharedContainers=project->data.value("containers",Json::object());
    Choices sharedContainerChoices;
    for (const auto& [id,definition]:sharedContainers.items())
        sharedContainerChoices.emplace_back(string(id),id);
    Choices handsChoices;
    for (const auto& [id,definition]:sharedContainers.items())
        if (definition.value("capacity",0)==1 && definition.value("stackLimit",100000)==1 &&
            id!=node.value("container",Json::object()).value("target",std::string{}))
            handsChoices.emplace_back(string(id),id);
    const auto itemChoices=[project]{
        Choices choices;
        try {
            for (const auto& [id,definition]:readContainerCatalog(*project).items)
                choices.emplace_back(string(definition.name+" ("+id+")"),id);
        } catch (const std::exception&) {}
        return choices;
    };
    Choices buildZoneChoices;
    const auto& sceneRoots=document->data.at("objects");
    if (const auto* owner=sceneOwner(sceneRoots,ids.front())) {
        for (const auto& choice:referenceChoices(sceneRoots,[&](const Json& candidate){
            return candidate.contains("buildZone") &&
                sceneOwner(sceneRoots,candidate.at("id").get_ref<const std::string&>())==owner;
        })) buildZoneChoices.emplace_back(choice.name,choice.id.toStdString());
    }
    const auto blueprintPaths=[project] {
        std::vector<std::string> paths;
        const auto assets=project->asset("Assets");
        if (fs::is_directory(assets)) for (const auto& entry:fs::recursive_directory_iterator(assets,fs::directory_options::skip_permission_denied))
            if (entry.path().extension()==".blueprint" && !entry.is_symlink() && entry.is_regular_file())
                paths.push_back(entry.path().lexically_relative(project->root()).generic_string());
        std::ranges::sort(paths);
        return paths;
    };
    if (node.contains("buildZone")) {
        const auto& zone=node.at("buildZone");
        component(QStringLiteral("Build Zone"),"buildZone");
        auto materialChoices=sharedContainerChoices;
        materialChoices.insert(materialChoices.begin(),{tr("Без материалов"),std::string{}});
        form.choose(tr("Контейнер материалов"),"materials",materialChoices,zone.value("materials",std::string{}));
        form.number(tr("Ширина, px"),"width",zone.value("width",128.),1,8192,1);
        form.number(tr("Высота, px"),"height",zone.value("height",128.),1,8192,1);
        form.number(tr("Шаг, px"),"grid",zone.value("grid",16.),1,256,1);
        const auto reserved=zone.value("reserved",Json::array());
        form.button(tr("Зарезервированные проходы… (%1)").arg(reserved.size()),[this,send,reserved]{
            bool accepted=false;
            const auto value=QInputDialog::getMultiLineText(this,tr("Зарезервированные проходы"),
                tr("Прямоугольники [x, y, ширина, высота] в пикселях относительно начала зоны."),
                string(reserved.dump(2)),&accepted);
            if (!accepted) return;
            try {
                send({"buildZone","reserved",Json::parse(value.toStdString())});
            } catch (const std::exception& error) {
                QMessageBox::warning(this,tr("Зарезервированные проходы"),QString::fromUtf8(error.what()));
            }
        });
        const auto blueprints=zone.value("blueprints",std::vector<std::string>{});
        form.button(tr("Чертежи… (%1)").arg(blueprints.size()),[this,send,blueprints,blueprintPaths]{
            QDialog dialog(this);
            dialog.setWindowTitle(tr("Чертежи зоны"));
            auto* layout=new QVBoxLayout(&dialog);
            auto* list=new QListWidget(&dialog);
            for (const auto& path:blueprintPaths()) {
                auto* item=new QListWidgetItem(string(path),list);
                item->setCheckState(std::ranges::find(blueprints,path)!=blueprints.end()?Qt::Checked:Qt::Unchecked);
            }
            layout->addWidget(list);
            auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
            layout->addWidget(buttons);
            connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
            connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
            if (dialog.exec()!=QDialog::Accepted) return;
            auto selection=Json::array();
            for (int i=0;i<list->count();++i)
                if (list->item(i)->checkState()==Qt::Checked) selection.push_back(list->item(i)->text().toStdString());
            send({"buildZone","blueprints",std::move(selection)});
        });
    }
    if (node.contains("buildDesk")) {
        const auto& desk=node.at("buildDesk");
        component(QStringLiteral("Build Desk"),"buildDesk");
        form.choose(tr("Строительная зона"),"zone",buildZoneChoices,desk.value("zone",std::string{}));
        form.number(tr("Дальность, px"),"reach",desk.value("reach",24.),1,4096,1);
    }
    Choices recipeChoices;
    const auto recipes=project->data.value("recipes",Json::object());
    for (const auto& [id,recipe]:recipes.items())
        recipeChoices.emplace_back(string(recipe.value("name",id)+" ("+id+")"),id);
    if (node.contains("resourceNode")) {
        const auto& resource=node.at("resourceNode");
        component(QStringLiteral("Resource Node"),"resourceNode");
        auto tools=itemChoices();
        tools.insert(tools.begin(),{tr("Любой"),""});
        form.choose(tr("Инструмент"),"tool",tools,resource.value("tool",std::string{}));
        auto sources=sharedContainerChoices;
        sources.insert(sources.begin(),{tr("Сумка игрока"),""});
        form.choose(tr("Где искать инструмент"),"toolContainer",sources,resource.value("toolContainer",std::string{}));
        form.number(tr("Шагов работы"),"hits",resource.value("hits",1),1,100000,0);
        form.number(tr("Дальность, px"),"reach",resource.value("reach",24.),1,4096,1);
        Choices energy{{tr("Без счётчика"),""}};
        const auto variables=variableDefaults(project->data);
        for (const auto& [key,value]:variables.items())
            if (value.is_number_integer()) energy.emplace_back(string(key),key);
        form.choose(tr("Переменная энергии"),"energyVariable",energy,resource.value("energyVariable",std::string{}));
        form.number(tr("Энергия за шаг"),"energy",resource.value("energy",0),0,100000,0);
        Choices states{{tr("Сохранить текущий вид"),""}};
        for (const auto& state:node.value("states",Json::array()))
            states.emplace_back(string(state.at("id")),state.at("id"));
        form.choose(tr("Состояние после добычи"),"depletedState",states,resource.value("depletedState",std::string{}));
        const auto drops=resource.value("drops",Json::array());
        form.button(tr("Добыча… (%1)").arg(drops.size()),[this,drops,send]{
            bool accepted=false;
            const auto source=QInputDialog::getMultiLineText(this,tr("Добыча Resource Node"),
                tr("Массив Item World. Укажите item, count, pickup (bag или carry) и смещение x, y."),
                string(drops.dump(2)),&accepted);
            if (!accepted) return;
            try { send({"resourceNode","drops",Json::parse(source.toStdString())}); }
            catch (const std::exception& error) { QMessageBox::warning(this,tr("Добыча"),QString::fromUtf8(error.what())); }
        });
    }
    if (node.contains("craftStation")) {
        const auto& point=node.at("craftStation");
        component(QStringLiteral("Crafting Station"),"craftStation");
        form.choose(tr("Рецепт"),"recipe",recipeChoices,point.value("recipe",std::string{}));
        form.number(tr("Дальность, px"),"reach",point.value("reach",24.),1,4096,1);
        form.number(tr("Тактов за нажатие"),"workTicks",point.value("workTicks",30),1,3600,0);
        form.flag(tr("Принимать груз из рук"),"acceptCarry",point.value("acceptCarry",false));
    }
    if (node.contains("itemWorld")) {
        const auto& item=node.at("itemWorld");
        component(QStringLiteral("Item World"),"itemWorld");
        form.choose(tr("Предмет"),"item",itemChoices(),item.value("item",std::string{}));
        form.choose(tr("Поднять"),"pickup",{{tr("В сумку"),"bag"},{tr("В руки"),"carry"}},item.value("pickup","bag"));
        form.number(tr("Количество"),"count",item.value("count",1),1,100000,0);
        form.number(tr("Размер спрайта, px"),"size",item.value("size",16.),1,512,1);
        form.number(tr("Радиус слияния, px"),"mergeRadius",item.value("mergeRadius",12.),0,256,1);
        form.number(tr("Дальность, px"),"reach",item.value("reach",20.),1,4096,1);
    }
    if (node.contains("inventoryMagnet")) {
        const auto& magnet=node.at("inventoryMagnet");
        component(QStringLiteral("Inventory Magnet"),"inventoryMagnet");
        auto choices=sharedContainerChoices;
        if (node.contains("container")) choices.insert(choices.begin(),{tr("Container объекта"),""});
        form.choose(tr("Приёмник"),"target",choices,magnet.value("target",std::string{}));
        form.number(tr("Радиус, px"),"radius",magnet.value("radius",64.),1,4096,1);
        const auto radius=magnet.value("radius",64.);
        form.number(tr("Радиус контакта, px"),"contactRadius",magnet.value("contactRadius",std::min(6.,radius)),1,radius,1);
        form.number(tr("Скорость, px/с"),"speed",magnet.value("speed",160.),1,4096,1);
    }
    if (node.contains("carry")) {
        const auto& carry=node.at("carry");
        component(QStringLiteral("Carry"),"carry");
        form.choose(tr("Контейнер рук"),"target",handsChoices,carry.value("target",std::string{}));
        form.number(tr("Множитель скорости"),"speedFactor",carry.value("speedFactor",.75),.05,1.,2);
    }
    if (node.contains("container") || node.contains("containerWorld")) {
        if (!hasContainerWorldPackage(*project))
            form.row(tr("Asset Store"),new QLabel(tr("Установите C-Novel · Container World"),body));
    }
    if (node.contains("container")) {
        const auto& container=node.at("container");
        const auto target=container.value("target",std::string{});
        component(QStringLiteral("Container"),"container");
        auto choices=sharedContainerChoices;
        choices.insert(choices.begin(),{tr("Свой контейнер"),""});
        form.choose(tr("Источник"),"target",choices,target);
        if (target.empty()) {
            form.number(tr("Слоты"),"capacity",container.value("capacity",8),1,4096,0);
            if (node.contains("health")) form.flag(tr("Содержимое выпадает при разрушении"),"dropOnDefeat",container.value("dropOnDefeat",false));
            form.number(tr("Лимит стака"),"stackLimit",container.value("stackLimit",100000),1,100000,0);
            const auto initialSlots=container.value("initialSlots",Json::array());
            form.button(tr("Начальные стаки… (%1)").arg(initialSlots.size()),[this,send,initialSlots]{
                bool accepted=false;
                const auto source=QInputDialog::getMultiLineText(this,tr("Начальные стаки"),
                    tr("Массив слотов с item, count и необязательным quality. Пустой слот задаётся null."),
                    string(initialSlots.dump(2)),&accepted);
                if (!accepted) return;
                try { send({"container","initialSlots",Json::parse(source.toStdString())}); }
                catch (const std::exception& error) { QMessageBox::warning(this,tr("Начальные стаки"),QString::fromUtf8(error.what())); }
            });
        }
    }
    if (node.contains("containerWorld")) {
        const auto& settings=node.at("containerWorld");
        component(QStringLiteral("Container World"),"containerWorld");
        auto choices=sharedContainerChoices;
        if (node.contains("container")) choices.insert(choices.begin(),{tr("Container объекта"),""});
        form.choose(tr("Хранилище"),"target",choices,settings.value("target",std::string{}));
        form.number(tr("Дальность, px"),"reach",settings.value("reach",20.),0.01,4096,2);
        form.flag(tr("Принимать груз из рук"),"acceptCarry",settings.value("acceptCarry",false));
    }
    if (node.contains("mapItems")) {
        component(QStringLiteral("Map Items"),"mapItems");
        if (mechanic) inheritedGrid();
    }
    if (tileObject) {
        const auto atlasAction=[this,project,document,id=ids.front()](auto action) {
            try {
                const auto* map=sceneOwner(document->data.at("objects"),id);
                if (!map || sceneObjectType(*map)!="Map2D") return;
                action(loadSceneMap2D(*project,document->data.at("objects"),*map).atlases);
            } catch (const std::exception& failure) {
                QMessageBox::warning(this,tr("Редактор тайлов"),studioDiagnostic(failure.what()));
            }
        };
        const auto& tile=node.at("tile");
        const auto base=tile.at("gid").get<std::uint32_t>()&tileGidMask;
        form.group(QStringLiteral("Tile 2D"),"tile","tile");
        form.row(tr("Клетка"),new QLabel(QStringLiteral("%1, %2").arg(tile.at("x").get<int>()).arg(tile.at("y").get<int>()),body));
        form.button(tr("Тайл атласа · %1").arg(base),[this,base,send,atlasAction]{
            atlasAction([&](const auto& atlases){
                if (const auto gid=pickAtlasTile(this,atlases,base);gid && *gid!=base) send({"tile","gid",*gid});
            });
        })->setObjectName("inspectorTileTexture");
        if (node.contains("smartTile")) {
            const auto data=node.at("smartTile");
            component(QStringLiteral("Smart Tile 2D"),"smartTile");
            form.flag(tr("Включён"),"enabled",data.value("enabled",true));
            form.button(tr("Правила… (%1)").arg(data.value("rules",Json::array()).size()),[this,base,data,send,atlasAction]{
                atlasAction([&](const auto& atlases){
                    readSmartTile(data);
                    if (const auto edit=editSmartTile(this,atlases,base,data)) send({"component","smartTile",*edit});
                });
            })->setObjectName("inspectorSmartTileRules");
        }
    }
    if (isTileLayerObject(node)) {
        const auto& layer=node.at("tileLayer");
        component(tr("Tile Map 2D"),"tileLayer");
        auto* order=form.numberField(tr("Order In Layers"),"orderInLayers",tileLayerOrder(layer),
                                     -maxTileLayerOrder,maxTileLayerOrder,0);
        order->setToolTip(tr("Меньшие значения рисуются раньше. Слои с положительным порядком рисуются над объектами карты."));
        form.row(tr("Order In Layers"),order);
        form.flag(tr("Коллизия"),"collision",layer.value("collision",false));
    }
    const auto artwork=[&](const Json& sprite) {
        const auto asset=sprite.value("asset",std::string{});
        form.text(tr("Ассет"),"asset",asset,Form::InputKind::Asset);
        if (fs::path(asset).extension()==".furniture") {
            try {
                const auto definition=readJson(project->asset(asset));
                Choices choices;
                for (const auto& [key,view] : definition.at("views").items()) choices.emplace_back(string(key),key);
                form.choose(tr("Ракурс"),"orientation",choices,sprite.value("orientation",definition.value("defaultView",std::string{"front"})));
            } catch (const std::exception& failure) { form.fields->addRow(new QLabel(studioDiagnostic(failure.what()),body)); }
        } else {
            form.number(tr("Ширина"),"width",sprite.value("width",16.),1,4096);
            form.number(tr("Высота"),"height",sprite.value("height",16.),1,4096);
        }
        form.number(tr("Сдвиг глубины"),"depthOffset",sprite.value("depthOffset",0.),-100000,100000);
        form.flag(tr("Над игроком"),"overhead",sprite.value("overhead",false));
    };
    auto placement=std::optional<FurnitureKind>{};
    if (node.contains("sprite")) {
        const auto& sprite=node.at("sprite");
        component("Sprite","sprite");
        if (type=="Player") {
            form.text(tr("Ассет PNG"),"asset",sprite.value("asset",std::string{}),Form::InputKind::Asset);
            form.number(tr("Ширина"),"width",sprite.value("width",24.),1,4096);
            form.number(tr("Высота"),"height",sprite.value("height",28.),1,4096);
        } else {
            placement=spritePlacement(sprite);
            form.choose(tr("Размещение"),"placement",{{tr("Из ассета"),""},{"Floor Decor Sprite","floor-decor"},
                {"Wall Decor Sprite","wall-decor"},{"Furniture Sprite","furniture"},{"Ceiling Overlay","ceiling-overlay"}},
                sprite.value("placement",std::string{}));
            if (placement==FurnitureKind::Ceiling)
                form.number(tr("Непрозрачность над игроком"),"coveredOpacity",sprite.value("coveredOpacity",.5),0,1);
            artwork(sprite);
            if (!node.contains("health")) {
                const bool anchored=sprite.value("anchorAtPosition",false);
                form.flag(tr("Позиция объекта — якорь спрайта"),"anchorAtPosition",anchored);
                if (anchored) {
                    const auto coordinate=[&](const char* key)->std::optional<double> {
                        if (sprite.contains(key)) return sprite.at(key).get<double>();
                        return std::nullopt;
                    };
                    form.axisFields(tr("Якорь спрайта"),"anchorX","anchorY",coordinate("anchorX"),coordinate("anchorY"),
                        -100000,100000,6,true,tr("От левого верхнего угла. По умолчанию — центр нижнего края."));
                }
                form.axisFields(tr("Смещение спрайта"),"offsetX","offsetY",sprite.value("offsetX",0.),sprite.value("offsetY",0.),
                    -100000,100000,6);
            }
        }
    }
    if (node.contains("movement")) {
        const auto& movement=node.at("movement");
        component(QStringLiteral("Movement"),"movement");
        form.flag(tr("Включён"),"enabled",movement.value("enabled",true));
        form.number(tr("Скорость, px/с"),"speed",movement.value("speed",86.),1,500,2);
    }
    if (!placement && node.contains("collider") && type=="Object") {
        component("Collider 2D","collider");
        form.section.clear();
        form.flag(tr("Блокирует проход"),"collider",node.value("collider",false),true);
        const auto sprite=node.value("sprite",Json::object());
        const auto bounds=node.value("colliderBounds",Json::array({0,0,
            sprite.value("width",node.value("width",16.)),sprite.value("height",node.value("height",16.))}));
        form.button(tr("Границы коллайдера…"),[this,bounds,commit=form.submit("colliderBounds")]{
            if (const auto updated=editColliderBounds(this,bounds)) commit(*updated);
        })->setObjectName("editColliderBounds");
    }
    if (node.contains("audioSource")) {
        component("Audio Source","audioSource");
        const auto& audio=node.at("audioSource");
        form.text(tr("Файл WAV, OGG или FLAC"),"asset",audio.value("asset",std::string{}),Form::InputKind::Asset);
        form.flag(tr("Audio Source включён"),"enabled",audio.value("enabled",true),true);
        form.flag(tr("Автозапуск"),"playOnAwake",audio.value("playOnAwake",false));
        form.flag(tr("По кругу"),"loop",audio.value("loop",false));
        form.number(tr("Громкость"),"volume",audio.value("volume",1.),0,1);
        form.choose(tr("Шина"),"bus",{{QStringLiteral("SFX"),"sfx"},{QStringLiteral("UI"),"ui"}},
                    audio.value("bus",std::string{"sfx"}));
        form.number(tr("Дальность, px"),"range",audio.value("range",0.),0,100000);
        const auto condition=audio.value("enabledWhen",Json{});
        form.choose(tr("Условие"),"enabledWhen",boolVariables(*project,*document,condition),condition);
        if (!condition.is_null()) form.flag(tr("Ожидаемое значение"),"enabledWhenValue",audio.value("enabledWhenValue",true));
    }
    if (node.contains("lightSource")) {
        component("Light Source","lightSource");
        lightForm(form,node.at("lightSource"),true);
    }
    const auto combatComponent=[&](const char* title,const char* key,const auto& fields) {
        if (!node.contains(key)) return;
        component(title,key);
        const auto& data=node.at(key);
        form.flag(tr("Включён"),"enabled",data.value("enabled",true));
        fields(data);
    };
    combatComponent("Script","script",[&](const Json& data) {
        if (!versionTwo || kind==SceneObjectKind::WorldObject)
            form.choose(tr("Режим"),"mode",{{tr("Игровой скрипт"),"gameplay"},{tr("Поведение противника"),"behavior"}},
                        data.value("mode",std::string{"behavior"}));
        form.text(tr("Файл Lua"),"asset",data.value("asset",std::string{}),Form::InputKind::Script);
        if (scriptMode(data)==ScriptMode::Behavior && !node.contains("health"))
            form.row(tr("Запуск"),new QLabel(tr("Модуль поведения запускается у актёров с Health."),body));
        if (!multiple && scriptMode(data)==ScriptMode::Gameplay)
            form.button(tr("Параметры скрипта…"),[this,value=data.value("settings",Json::object()),
                                                submit=form.submit("settings")] {
                QDialog dialog(this);
                dialog.setWindowTitle(tr("Параметры скрипта"));
                dialog.resize(520,360);
                QVBoxLayout layout(&dialog);
                QPlainTextEdit json(string(value.dump(2)),&dialog);
                layout.addWidget(&json);
                QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
                layout.addWidget(&buttons);
                connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
                connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&] {
                    const auto settings=Json::parse(json.toPlainText().toStdString(),nullptr,false);
                    if (!settings.is_object()) {
                        QMessageBox::warning(&dialog,tr("Параметры скрипта"),tr("Укажите объект JSON."));
                        return;
                    }
                    submit(settings);
                    dialog.accept();
                });
                dialog.exec();
            })->setObjectName("editScriptSettings");
        if (data.value("asset","").empty())
            form.button(tr("Создать из шаблона…"),[this,id=ids.front()]{ if (onCreateLua) onCreateLua(id); });
    });
    combatComponent("Health","health",[&](const Json& data) {
        form.number(tr("Макс. здоровье"),"max",data.value("max",2.),1,1000,0);
    });
    combatComponent("Navigation Agent","navigationAgent",[&](const Json& data) {
        form.number(tr("Скорость, px/с"),"speed",data.value("speed",35.),1,300);
        form.number(tr("Размер коллайдера ног"),"footprint",data.value("footprint",8.),2,64);
        form.number(tr("Дальность зрения"),"sight",data.value("sight",88.),8,1024);
        form.number(tr("Дальность от точки появления"),"leash",data.value("leash",144.),8,2048);
        form.number(tr("Длина патруля"),"patrol",data.value("patrol",0.),0,512);
        form.flag(tr("Движение вдоль осей"),"axisAligned",data.value("axisAligned",false));
        form.number(tr("Дистанция отступления"),"retreatRange",data.value("retreatRange",0.),0,512);
    });
    combatComponent("Attack","attack",[&](const Json& data) {
        const auto mode=data.value("mode",std::string{"melee"});
        const auto range=data.value("range",18.);
        form.choose(tr("Вид"),"mode",{{tr("Ближняя"),"melee"},{tr("Снаряд"),"projectile"},
                                     {tr("Отмеченная область"),"groundArea"}},mode);
        form.number(tr("Урон"),"damage",data.value("damage",1.),1,1000,0);
        form.number(tr("Дистанция начала"),"range",range,3,512);
        if (mode!="projectile") form.number(tr("Радиус попадания"),"radius",data.value("radius",mode=="melee"?range+3:13.),1,512);
        form.number(tr("Подготовка, с"),"windup",data.value("windup",.43),.05,10);
        form.number(tr("Восстановление, с"),"recovery",data.value("recovery",.72),.05,10);
        form.number(tr("Оглушение от попадания, с"),"hitRecovery",data.value("hitRecovery",0.),0,10);
        if (mode=="projectile")
            form.number(tr("Скорость снаряда, px/с"),"projectileSpeed",data.value("projectileSpeed",85.),10,500);
    });
    combatComponent("Loot","loot",[&](const Json& data) {
        form.number(tr("Количество сфер"),"orbs",data.value("orbs",1.),0,999,0);
        form.number(tr("Вероятность"),"chance",data.value("chance",1.),0,1);
    });
    combatComponent("Spawner","spawner",[&](const Json& data) {
        form.text(tr("Шаблон Object"),"asset",data.value("asset",std::string{}),Form::InputKind::Asset);
        form.number(tr("Радиус активации"),"radius",data.value("radius",96.),8,4096);
        form.number(tr("Количество волн"),"waveCount",data.value("waveCount",1.),1,16,0);
        form.number(tr("Врагов в волне"),"enemiesPerWave",data.value("enemiesPerWave",1.),1,8,0);
        form.number(tr("Пауза между волнами, с"),"waveDelay",data.value("waveDelay",2.),0,300);
        form.number(tr("Повтор серии, с (0 — один раз)"),"respawnDelay",data.value("respawnDelay",0.),0,600);
    });
    if (node.contains("itemPickup")) {
        component(tr("Предмет для подбора"),"itemPickup");
        const auto catalog=readItemCatalog(*project);
        const auto& data=node.at("itemPickup");
        Choices choices{{tr("Выберите предмет"),""}};
        for (const auto& [id,item] : catalog.items) choices.emplace_back(string(item.name),id);
        form.choose(tr("Предмет"),"item",choices,data.value("item",std::string{}));
        form.number(tr("Количество"),"count",data.value("count",1.),1,99,0);
        form.number(tr("Дальность подбора"),"reach",data.value("reach",20.),1,128);
    }
    if (type=="Object" && node.contains("wall")) {
        const auto wall=readWallComponent(node);
        component("Wall","wall");
        form.number(tr("Ширина в клетках"),"columns",wall.columns,1,4096,0);
        form.number(tr("Ряды фасада"),"faceRows",wall.faceRows,0,4096,0);
        form.number(tr("Ряды верхушки"),"capRows",wall.capRows,0,4096,0);
    }
    if (type=="Light2D" || type=="Light") {
        form.group("Light Source","lightSource");
        lightForm(form,node,false);
    }
    if (type=="Furniture") {
        form.group("Sprite","sprite");
        artwork(node);
        form.button(tr("Преобразовать в Object"),[send]{ send({"convert","",nullptr}); });
    }
    bool canAddNovelView=false;
    if ((type=="Camera" && !node.contains("camera")) || (type=="Player" && !node.contains("player")) ||
        type=="Door2D" || type=="Trigger" || type=="Interaction2D" ||
        type=="ShadowCaster2D" || type=="Interface" || type=="VisualNovel") {
        form.group(tr("Свойства объекта"),"properties");
        if (type=="Camera" || type=="Trigger" || type=="Interaction2D" || type=="ShadowCaster2D") {
            const bool camera=type=="Camera";
            form.number(tr("Ширина"),"width",node.value("width",camera?480.:16.),camera?64:1,4096,camera?0:6);
            form.number(tr("Высота"),"height",node.value("height",camera?270.:16.),camera?64:1,4096,camera?0:6);
        }
        if (type=="Interface") {
            const auto asset=node.value("asset",std::string{});
            if (fs::path(asset).extension()==".ui") {
                try {
                    const auto doc=uiDocument(project->asset(asset));
                    if (doc.version==2) {
                        canAddNovelView=!multiple && !node.contains("novelView");
                        const auto canvas=node.value("canvas",Json::object());
                        form.group(tr("Экземпляр Canvas"),"canvas");
                        form.choose(tr("Ввод"),"input",{{tr("Из документа"),""},{tr("Модальный"),"modal"},
                                    {tr("Поверх игры"),"overlay"}},canvas.value("input",std::string{}));
                        if (doc.role==UiRole::Rpg && !node.contains("novelView"))
                            form.flag(tr("Открывать при входе"),"openOnStart",canvas.value("openOnStart",true));
                        form.number(tr("Порядок отрисовки"),"order",canvas.value("order",doc.order),-100000,100000,0);
                        form.number(tr("Приоритет HUD"),"priority",canvas.value("priority",0),-10000,10000,0);
                        form.choose(tr("Якорь HUD"),"anchor",{
                            {tr("Сверху слева"),"top-left"},{tr("Сверху"),"top"},{tr("Сверху справа"),"top-right"},
                            {tr("Слева"),"left"},{tr("По центру"),"center"},{tr("Справа"),"right"},
                            {tr("Снизу слева"),"bottom-left"},{tr("Снизу"),"bottom"},{tr("Снизу справа"),"bottom-right"}
                        },canvas.value("anchor",std::string{"top-left"}));
                        form.text(tr("ID начального фокуса"),"focus",canvas.value("focus",doc.focus));
                        if (!canvas.empty())
                            form.button(tr("Восстановить настройки документа"),[send]{ send({"canvas","reset",nullptr}); });
                    }
                } catch (const std::exception& failure) {
                    form.row(tr("Документ"),new QLabel(studioDiagnostic(failure.what()),body));
                }
            }
            if (node.contains("novelView") && !multiple) {
                form.group(QStringLiteral("Novel View"),"novelView",{},[send]{ send({"component","novelView",nullptr}); });
                form.text(tr("Файл персонажей"),"cast",node.at("novelView").value("cast",std::string{}),Form::InputKind::Asset);
            }
        }
        if (type=="Player" || type=="Door2D" || type=="Interaction2D" || type=="VisualNovel")
            form.text(tr("Ассет"),"asset",node.value("asset",std::string{}),Form::InputKind::Asset);
        if (type=="Player") {
            form.number(tr("Скорость"),"speed",node.value("speed",86.),1,500);
            form.choose(tr("Направление"),"orientation",{{tr("Вперёд"),"front"},{tr("Влево"),"left"},{tr("Вправо"),"right"}},node.value("orientation",std::string{"front"}));
        }
        if (type=="Door2D") {
            form.text(tr("Спрайт открытой двери"),"openAsset",node.value("openAsset",std::string{}),Form::InputKind::Asset);
            form.flag(tr("Изначально открыта"),"open",node.value("open",false));
            const auto condition=node.value("openWhen",Json{});
            form.choose(tr("Открыта по переменной"),"openWhen",boolVariables(*project,*document,condition),condition);
        }
        if (type=="VisualNovel") {
            form.text(tr("Начальная метка"),"entry",node.value("entry",std::string{}));
            Choices canvases{{tr("Из файла или по умолчанию"),""}};
            const auto story=node.value("asset",std::string{});
            if (!story.empty() && fs::is_regular_file(project->asset(story)) && isTextNovel(readText(project->asset(story)))) {
                for (const auto& candidate:document->data.at("objects")) {
                    const auto asset=candidate.value("asset",std::string{});
                    if (sceneObjectType(candidate)!="Interface" || fs::path(asset).extension()!=".ui") continue;
                    try {
                        if (uiDocument(project->asset(asset)).version==2)
                            canvases.emplace_back(string(objectEditorName(candidate)),candidate.at("id"));
                    } catch (const std::exception&) {}
                }
                form.choose(tr("Canvas сцены"),"viewCanvas",canvases,node.value("viewCanvas",std::string{}));
            }
            if (node.value("viewCanvas",std::string{}).empty())
                form.text(tr("Canvas View"),"layout",node.value("layout",std::string{}),Form::InputKind::Asset);
            form.flag(tr("Запуск при входе в сцену"),"autoplay",node.value("autoplay",false));
            form.choose(tr("Режим"),"mode",{{tr("Во весь экран"),"fullscreen"},{tr("Диалог с паузой"),"modal"},
                {tr("Радио поверх игры"),"overlay"}},node.value("mode",std::string{"modal"}));
        }
    }

    for (const auto* event : {"on_interaction","on_enter"}) {
        const bool interaction=std::string_view(event)=="on_interaction";
        if (!node.contains(event) && !(interaction && (type=="Trigger" || type=="Door2D" || type=="Interaction2D")) &&
            !(!interaction && type=="Trigger")) continue;
        std::function<void()> remove;
        if (interaction && type=="Object") remove=[send,event]{ send({"component",event,nullptr}); };
        form.group(interaction?tr("Interaction"):tr("При входе"),QString::fromLatin1(event),{},std::move(remove));
        if (interaction && type!="Door2D")
            form.number(tr("Дальность, px"),"reach",node.value("reach",20.),0,4096,2);
        const auto actions=node.value(event,Json::array());
        form.row(tr("Действий"),new QLabel(QString::number(actions.size()),body));
        form.button(tr("Настроить действия…"),[this,project,document,actions,send,event]{
            if (auto result=editInteraction(this,*project,*document,actions,event))
                send({"actions",event,*result});
        });
    }

    if (node.value("type","")=="Object" && !tileObject) {
        form.group(tr("Prefab"),"prefab");
        if (node.contains("prefab")) {
            form.row(tr("Источник"),new QLabel(string(node.at("prefab").at("asset")),body));
            form.button(tr("Обновить из Prefab"),[send]{ send({"prefab","refresh",nullptr}); });
        } else form.button(tr("Сохранить как Prefab…"),[this,id=ids.front()]{ if (onSavePrefab) onSavePrefab(id); });
    }
    if (tileObject || node.value("type","")=="Object" || hasCameraComponent(node) || versionTwo || canAddNovelView) {
        auto* add=new QPushButton(tr("+ Добавить компонент"),body);
        add->setObjectName("inspectorAddComponent");
        layout->addWidget(add);
        connect(add,&QPushButton::clicked,add,[add,node,send,tileObject,canAddTileLayer,canAddNovelView,versionTwo,kind,project,
                                             sharedContainerChoices,handsChoices,itemChoices,recipeChoices,buildZoneChoices,blueprintPaths,hasInventory=project->data.contains("inventory")]{
            QMenu menu(add);
            if (tileObject) {
                auto* smart=menu.addAction(QStringLiteral("Smart Tile 2D"),&menu,[send]{
                    send({"component","smartTile",{{"rules",Json::array()}}});
                });
                smart->setEnabled(!node.contains("smartTile"));
                menu.exec(add->mapToGlobal(QPoint(0,add->height())));
                return;
            }
            if (hasCameraComponent(node)) {
                auto* follow=menu.addAction(QStringLiteral("Follow Object"),&menu,[send]{
                    send({"component","followObject",Json::object()});
                });
                follow->setObjectName("addFollowObject");
                follow->setEnabled(!node.contains("followObject"));
                auto* scanlines=menu.addAction(QStringLiteral("CRT Scanlines"),&menu,[send]{
                    send({"component","crtScanlines",Json::object()});
                });
                scanlines->setObjectName("addCrtScanlines");
                scanlines->setEnabled(!node.contains("crtScanlines"));
            }
            if (node.value("type","")!="Object") {
                if (canAddNovelView)
                    menu.addAction(QStringLiteral("Novel View"),&menu,[send]{ send({"component","novelView",Json::object()}); })
                        ->setObjectName("addNovelView");
                if (versionTwo) {
                    auto* script=menu.addAction(QStringLiteral("Script"),&menu,[send]{
                        send({"component","script",{{"mode","gameplay"}}});
                    });
                    script->setEnabled(!node.contains("script"));
                }
                menu.exec(add->mapToGlobal(QPoint(0,add->height())));
                return;
            }
            const std::pair<const char*,Json> definitions[]={
                {"sprite",Json::object()},{"collider",true},{"audioSource",Json::object()},
                {"lightSource",{{"offsetX",8},{"offsetY",8},{"radius",56},{"intensity",.65},{"color","#FFDDA6"}}},
                {"on_interaction",Json::array()},{"script",{{"mode","gameplay"}}},{"health",{{"max",2}}},
                {"navigationAgent",Json::object()},{"attack",Json::object()},{"loot",Json::object()},{"spawner",Json::object()},{"wall",Json::object()}};
            const QStringList labels={"Sprite","Collider 2D","Audio Source","Light Source","Interaction","Script","Health","Navigation Agent","Attack","Loot","Spawner","Wall"};
            for (std::size_t i=0;i<std::size(definitions);++i) {
                const auto& [key,value]=definitions[i];
                if (versionTwo && !componentSupportsObject(key,kind)) continue;
                auto* action=menu.addAction(labels.at(i),&menu,[send,key,value]{ send({"component",key,value}); });
                action->setEnabled(!node.contains(key) && !(std::string_view(key)=="collider" && (node.contains("itemPickup") || node.contains("itemWorld"))));
            }
            const auto addRole=[&](const char* title,const char* key,Json settings,bool allowed=true){
                if (versionTwo && !componentSupportsObject(key,kind)) return;
                auto* action=menu.addAction(QString::fromLatin1(title),&menu,[send,key,settings]{
                    send({"component",key,settings});
                });
                action->setEnabled(allowed && !node.contains(key));
            };
            addRole("Camera","camera",{{"width",480},{"height",270}});
            addRole("Player","player",Json::object());
            addRole("Movement","movement",{{"speed",86}},node.contains("player"));
            addRole("Map Items","mapItems",Json::object());
            const auto hasProduction=node.contains("resourceNode") || node.contains("craftStation");
            if (const auto choices=itemChoices();!choices.empty()) {
                const auto& item=choices.front().second;
                addRole("Item World","itemWorld",{{"item",item}},
                    !hasProduction && !node.contains("itemPickup") && !node.value("collider",false));
                addRole("Resource Node","resourceNode",{{"drops",Json::array({{{"item",item}}})}},
                    !hasProduction && !node.contains("itemWorld") && !node.contains("itemPickup") && !node.contains("containerWorld"));
            }
            if (!recipeChoices.empty())
                addRole("Crafting Station","craftStation",{{"recipe",recipeChoices.front().second}},
                    !hasProduction && !node.contains("itemWorld") && !node.contains("itemPickup") && !node.contains("containerWorld"));
            if (hasConstructionPackage(*project)) {
                if (const auto paths=blueprintPaths();!paths.empty()) {
                    auto first=paths.front();
                    const auto materials=sharedContainerChoices.empty()?std::string{}:sharedContainerChoices.front().second.get<std::string>();
                    if (materials.empty()) {
                        const auto example=fs::path(constructionPackage.folder())/"garden-bench.blueprint";
                        if (std::ranges::find(paths,example.generic_string())!=paths.end()) first=example.generic_string();
                    }
                    addRole("Build Zone","buildZone",{{"materials",materials},{"blueprints",Json::array({first})}});
                }
                if (!buildZoneChoices.empty())
                    addRole("Build Desk","buildDesk",{{"zone",buildZoneChoices.front().second}},!hasProduction && !node.contains("containerWorld"));
            }
            const auto ownContainer=node.contains("container");
            const auto magnetTarget=ownContainer || sharedContainerChoices.empty()?Json(""):sharedContainerChoices.front().second;
            addRole("Inventory Magnet","inventoryMagnet",{{"target",magnetTarget}},ownContainer || !sharedContainerChoices.empty());
            if (node.contains("player") && !handsChoices.empty())
                addRole("Carry","carry",{{"target",handsChoices.front().second}});
            if (hasContainerWorldPackage(*project)) {
                addRole("Container","container",{{"capacity",8}});
                const auto hasOwned=node.contains("container");
                const auto target=hasOwned || sharedContainerChoices.empty()?Json(""):sharedContainerChoices.front().second;
                addRole("Container World","containerWorld",{{"target",target},{"reach",20}},
                    !hasProduction && (hasOwned || !sharedContainerChoices.empty()));
            }
            if (hasInventory && (!versionTwo || componentSupportsObject("itemPickup",kind))) {
                auto* pickup=menu.addAction(tr("Предмет для подбора"),&menu,[send]{
                    send({"component","itemPickup",{{"item",""}}});
                });
                pickup->setEnabled(!node.contains("itemPickup") && !node.value("collider",false));
            }
            if (canAddTileLayer && (!versionTwo || componentSupportsObject("tileLayer",kind))) {
                auto* layer=menu.addAction(tr("Tile Map 2D"),&menu,[send]{
                    send({"component","tileLayer",{{"orderInLayers",0}}});
                });
                layer->setObjectName("addTileMapComponent");
                layer->setEnabled(!node.contains("tileLayer"));
            }
            menu.exec(add->mapToGlobal(QPoint(0,add->height())));
        });
    }
    for (auto* editor : body->findChildren<QLineEdit*>()) editor->installEventFilter(this);
    layout->addStretch();
    if (sameDocument) {
        verticalScrollBar()->setValue(scroll);
        if (!fieldWithFocus.isEmpty()) if (auto* field=body->findChild<QWidget*>(fieldWithFocus)) {
            const QPointer<QWidget> replacement(field);
            QTimer::singleShot(0,this,[this,generation,replacement]{
                if (generation_==generation && replacement && replacement->isVisible()) replacement->setFocus();
            });
        }
    }
}

bool InspectorPanel::eventFilter(QObject* watched,QEvent* event) {
    if (event->type()==QEvent::KeyPress || event->type()==QEvent::ShortcutOverride) {
        auto* key=static_cast<QKeyEvent*>(event);
        const bool undo=key->matches(QKeySequence::Undo);
        const bool redo=key->matches(QKeySequence::Redo);
        const auto* field=qobject_cast<QLineEdit*>(watched);
        if ((undo || redo) && field && !field->isModified() && onHistory) {
            key->accept();
            if (event->type()==QEvent::KeyPress) onHistory(redo);
            return true;
        }
    }
    return QScrollArea::eventFilter(watched,event);
}

}
