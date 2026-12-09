#include "Studio/HierarchyEditing.hpp"
#include "Studio/Qt/InteractionEditor.hpp"
#include "Studio/Qt/InspectorControls.hpp"

#include "Core/Gameplay.hpp"
#include "Core/GameplayModules.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace cn::studio::qt {
namespace {
QString string(const std::string& value) { return QString::fromStdString(value); }

const std::pair<const char*,const char*> kinds[]={
    {"start_novel",QT_TR_NOOP("Запустить новеллу")},{"load_scene",QT_TR_NOOP("Открыть сцену")},
    {"toggle_light",QT_TR_NOOP("Переключить свет")},{"play_audio",QT_TR_NOOP("Проиграть звук")},
    {"stop_audio",QT_TR_NOOP("Остановить звук")},{"set_audio_enabled",QT_TR_NOOP("Установить состояние звука")},
    {"set_variable",QT_TR_NOOP("Установить переменную")},{"toggle_variable",QT_TR_NOOP("Переключить переменную")}
};

QString title(const Project& project,const std::string& kind) {
    for (const auto& [key,label] : kinds)
        if (key==kind) return QObject::tr(label);
    for (const auto* action:moduleActions(project.data))
        if (action->id==kind) return QString::fromUtf8(action->label.data(),qsizetype(action->label.size()));
    return string(kind);
}

bool variableAction(std::string_view kind) { return kind=="set_variable" || kind=="toggle_variable"; }

std::optional<Json> editAction(QWidget* parent,const Project& project,const Document& document,Json action) {
    QDialog dialog(parent);
    styleInspector(dialog);
    dialog.setWindowTitle(QObject::tr("Действие"));
    dialog.resize(500,240);
    QFormLayout form(&dialog);
    auto* kind=new InspectorChoice(&dialog);
    auto* target=new InspectorChoice(&dialog);
    auto* variableField=new InspectorChoice(&dialog);
    auto* map=new InspectorChoice(&dialog);
    auto* spawn=new QLineEdit(&dialog);
    auto* value=new QLineEdit(&dialog);
    auto* enable=new InspectorCheckBox(QObject::tr("Включён"),&dialog);
    auto* error=new QLabel(&dialog);
    error->setWordWrap(true);
    form.addRow(QObject::tr("Тип"),kind);
    form.addRow(QObject::tr("Цель"),target);
    form.addRow(QObject::tr("Переменная"),variableField);
    form.addRow(QObject::tr("Карта сцены"),map);
    form.addRow(QObject::tr("Точка появления"),spawn);
    form.addRow(QObject::tr("Значение (JSON)"),value);
    form.addRow(QObject::tr("Audio Source"),enable);
    form.addRow(error);
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    form.addRow(&buttons);
    for (const auto& [key,label] : kinds) kind->addItem(QObject::tr(label),QString::fromLatin1(key));
    const auto available=moduleActions(project.data);
    for (const auto* entry:available)
        kind->addItem(QString::fromUtf8(entry->label.data(),qsizetype(entry->label.size())),
                      QString::fromUtf8(entry->id.data(),qsizetype(entry->id.size())));
    const auto oldKind=action.value("type",std::string{"start_novel"});
    kind->setCurrentIndex(std::max(0,kind->findData(string(oldKind))));
    const auto game=variableDefaults(project.data);
    const auto scene=variableDefaults(document.data);
    const auto existing=action.value("variable",Json{});
    const auto initialTarget=action.value("target",std::string{});
    spawn->setText(string(action.value("spawn",std::string{})));
    enable->setChecked(action.contains("value") && action.at("value").is_boolean() && action.at("value").get<bool>());

    const auto refreshMaps=[&]{
        map->clear();
        map->addItem(QObject::tr("Стартовая карта сцены"),QString{});
        const auto id=target->currentData().toString().toStdString();
        if (id.empty() || kind->currentData().toString()!="load_scene") return;
        try {
            const auto file=project.scenePath(id);
            const auto source=file==document.path?document.data:readJson(file);
            const auto collect=[&](auto& self,const Json& nodes)->void {
                for (const auto& node : nodes) {
                    if (!node.value("enabled",true)) continue;
                    if (node.value("type","")=="Map2D" && !node.value("asset","").empty())
                        map->addItem(string(objectEditorName(node)),string(node.at("id")));
                    if (node.contains("children")) self(self,node.at("children"));
                }
            };
            collect(collect,source.at("objects"));
            if (id==initialTarget)
                map->setCurrentIndex(std::max(0,map->findData(string(action.value("map",std::string{})))));
        } catch (const std::exception& failure) { error->setText(QString::fromUtf8(failure.what())); }
    };
    QObject::connect(target,&QComboBox::activated,&dialog,[&]{ refreshMaps(); });
    const auto refresh=[&]{
        const auto selectedKind=kind->currentData().toString().toStdString();
        const bool usesVariable=variableAction(selectedKind);
        form.setRowVisible(target,!usesVariable);
        form.setRowVisible(variableField,usesVariable);
        form.setRowVisible(map,selectedKind=="load_scene");
        form.setRowVisible(spawn,selectedKind=="load_scene");
        form.setRowVisible(value,selectedKind=="set_variable");
        form.setRowVisible(enable,selectedKind=="set_audio_enabled");
        target->clear();
        variableField->clear();
        if (usesVariable) {
            for (const auto& [scope,variables] : {std::pair{"game",&game},std::pair{"scene",&scene}})
                for (const auto& [id,data] : variables->items()) {
                    if (selectedKind=="toggle_variable" && !data.is_boolean()) continue;
                    const Json ref={{"scope",scope},{"name",id}};
                    variableField->addItem(string(std::string(scope)+" / "+id),string(ref.dump()));
                }
            if (!existing.is_null()) {
                const auto index=variableField->findData(string(existing.dump()));
                if (index>=0) variableField->setCurrentIndex(index);
            }
            if (selectedKind=="set_variable" && variableField->currentIndex()>=0) {
                const auto ref=readVariableRef(Json::parse(variableField->currentData().toString().toStdString()));
                value->setText(string((selectedKind==oldKind && action.contains("value")?action.at("value"):variable(ref,game,scene)).dump()));
            }
        } else if (selectedKind=="load_scene") {
            for (const auto& [id,file] : project.data.at("scenes").items()) target->addItem(string(id),string(id));
        } else if (std::ranges::any_of(available,[&](const auto* entry){ return entry->id==selectedKind; })) {
            for (const auto& [id,label]:moduleActionTargets(project.data,selectedKind))
                target->addItem(string(label),string(id));
        } else {
            const auto collect=[&](auto& self,const Json& nodes) -> void {
                for (const auto& node : nodes) {
                    const auto type=sceneObjectType(node);
                    const bool matches=selectedKind=="start_novel"?type=="VisualNovel":
                        selectedKind=="toggle_light"?type=="Light2D" || type=="Light" || node.contains("lightSource"):
                        node.contains("audioSource");
                    if (matches) {
                        const auto id=node.at("id").get<std::string>();
                        target->addItem(string(objectEditorName(node)+" · "+id),string(id));
                    }
                    if (node.contains("children")) self(self,node.at("children"));
                }
            };
            collect(collect,document.data.at("objects"));
        }
        if (!usesVariable) {
            const auto desired=initialTarget.empty() && selectedKind.find("audio")!=std::string::npos?
                document.selected:initialTarget;
            const auto index=target->findData(string(desired));
            if (index>=0) target->setCurrentIndex(index);
        }
        refreshMaps();
    };
    QObject::connect(kind,&QComboBox::activated,&dialog,[&]{ refresh(); });
    QObject::connect(variableField,&QComboBox::activated,&dialog,[&]{
        const auto ref=readVariableRef(Json::parse(variableField->currentData().toString().toStdString()));
        value->setText(string(variable(ref,game,scene).dump()));
    });
    QObject::connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    QObject::connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&]{
        try {
            const auto type=kind->currentData().toString().toStdString();
            Json edited=type==oldKind?action:Json::object();
            edited["type"]=type;
            if (variableAction(type)) {
                if (variableField->currentIndex()<0) throw std::runtime_error("Выберите переменную");
                edited["variable"]=Json::parse(variableField->currentData().toString().toStdString());
                if (type=="set_variable") edited["value"]=Json::parse(value->text().toStdString());
            } else {
                if (target->currentIndex()<0) throw std::runtime_error("Выберите цель");
                edited["target"]=target->currentData().toString().toStdString();
                if (type=="load_scene") {
                    const auto selectedMap=map->currentData().toString().toStdString();
                    if (selectedMap.empty()) edited.erase("map");
                    else edited["map"]=selectedMap;
                    if (spawn->text().trimmed().isEmpty()) edited.erase("spawn");
                    else edited["spawn"]=spawn->text().trimmed().toStdString();
                }
                if (type=="set_audio_enabled") edited["value"]=enable->isChecked();
            }
            action=std::move(edited);
            dialog.accept();
        } catch (const std::exception& failure) { error->setText(QString::fromUtf8(failure.what())); }
    });
    refresh();
    if (dialog.exec()!=QDialog::Accepted) return std::nullopt;
    return action;
}

}

std::optional<Json> editInteraction(QWidget* parent,const Project& project,const Document& document,
                                    const Json& actions,const char* event) {
    QDialog dialog(parent);
    styleInspector(dialog);
    dialog.setWindowTitle(QObject::tr("Действия взаимодействия"));
    dialog.resize(530,380);
    QVBoxLayout layout(&dialog);
    QListWidget list(&dialog);
    layout.addWidget(&list,1);
    auto edited=actions;
    const auto populate=[&](int row){
        list.clear();
        for (const auto& action : edited) {
            const auto kind=action.value("type",std::string{});
            const auto detail=action.contains("target")?action.value("target",std::string{}):
                action.value("variable",Json::object()).value("name",std::string{});
            const auto label=title(project,kind);
            list.addItem(detail.empty()?label:label+QStringLiteral(" · ")+string(detail));
        }
        if (list.count()) list.setCurrentRow(std::clamp(row,0,list.count()-1));
    };
    const auto useRow=[&](const std::function<void(int)>& edit){
        if (const auto row=list.currentRow(); row>=0) edit(row);
    };
    auto* toolbar=new QHBoxLayout;
    layout.addLayout(toolbar);
    const auto button=[&](const QString& name,std::function<void()> handler){
        auto* item=new QPushButton(name,&dialog);
        QObject::connect(item,&QPushButton::clicked,&dialog,std::move(handler));
        toolbar->addWidget(item);
    };
    button(QObject::tr("Добавить…"),[&]{
        if (auto result=editAction(&dialog,project,document,Json::object())) {
            edited.push_back(*result); populate(static_cast<int>(edited.size()-1));
        }
    });
    button(QObject::tr("Изменить…"),[&]{
        useRow([&](int row){ if (auto result=editAction(&dialog,project,document,edited.at(row))) {
            edited.at(row)=*result; populate(row);
        } });
    });
    button(QObject::tr("Удалить"),[&]{ useRow([&](int row){ edited.erase(row); populate(row); }); });
    button(QObject::tr("Выше"),[&]{ useRow([&](int row){ if (row>0) { std::swap(edited.at(row),edited.at(row-1)); populate(row-1); } }); });
    button(QObject::tr("Ниже"),[&]{ useRow([&](int row){
        if (row+1<list.count()) { std::swap(edited.at(row),edited.at(row+1)); populate(row+1); }
    }); });
    QLabel error(&dialog);
    error.setWordWrap(true);
    layout.addWidget(&error);
    QDialogButtonBox buttons(QDialogButtonBox::Save|QDialogButtonBox::Cancel,&dialog);
    layout.addWidget(&buttons);
    QObject::connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    QObject::connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&]{
        try {
            auto node=*findNode(document.data.at("objects"),document.selected);
            node[event]=edited;
            readInteraction(project,node,variableDefaults(project.data),variableDefaults(document.data),event);
            dialog.accept();
        } catch (const std::exception& failure) { error.setText(QString::fromUtf8(failure.what())); }
    });
    populate(0);
    if (dialog.exec()!=QDialog::Accepted) return std::nullopt;
    return edited;
}

}
