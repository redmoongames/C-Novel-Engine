#include "Studio/HierarchyEditing.hpp"
#include "Studio/Qt/StudioTranslator.hpp"
#include "Studio/Qt/InteractionEditor.hpp"
#include "Studio/Qt/InspectorControls.hpp"

#include "Core/Gameplay.hpp"
#include "Core/GameplayModules.hpp"
#include "Core/Interface.hpp"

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
    {"set_variable",QT_TR_NOOP("Установить переменную")},{"toggle_variable",QT_TR_NOOP("Переключить переменную")},
    {"script_event",QT_TR_NOOP("Отправить событие скрипту")},{"open_ui",QT_TR_NOOP("Открыть Canvas")},
    {"close_ui",QT_TR_NOOP("Закрыть Canvas")},{"toggle_ui",QT_TR_NOOP("Переключить Canvas")},
    {"set_state",QT_TR_NOOP("Установить состояние объекта")},{"quest.signal",QT_TR_NOOP("Обновить цель задания")},
    {"set_time",QT_TR_NOOP("Установить игровое время")},{"teleport",QT_TR_NOOP("Переместить игрока")},
    {"wait",QT_TR_NOOP("Подождать")},{"play_animation",QT_TR_NOOP("Проиграть анимацию")}
};

QString title(const Project& project,const std::string& kind) {
    for (const auto& [key,label] : kinds)
        if (key==kind) return QObject::tr(label);
    for (const auto* action:moduleActions(project.data))
        if (action->id==kind) {
            if (kind=="achievement.unlock") return QObject::tr("Выдать достижение");
            return QString::fromUtf8(action->label.data(),qsizetype(action->label.size()));
        }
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
    auto* event=new QLineEdit(&dialog);
    auto* payload=new QLineEdit(&dialog);
    auto* objectState=new QLineEdit(&dialog);
    auto* conditions=new QLineEdit(&dialog);
    auto* enable=new InspectorCheckBox(QObject::tr("Включён"),&dialog);
    auto* error=new QLabel(&dialog);
    error->setWordWrap(true);
    form.addRow(QObject::tr("Тип"),kind);
    form.addRow(QObject::tr("Цель"),target);
    form.addRow(QObject::tr("Переменная"),variableField);
    form.addRow(QObject::tr("Карта сцены"),map);
    form.addRow(QObject::tr("Точка появления"),spawn);
    form.addRow(QObject::tr("Значение (JSON)"),value);
    form.addRow(QObject::tr("Событие"),event);
    form.addRow(QObject::tr("Данные события (JSON)"),payload);
    form.addRow(QObject::tr("ID состояния или клипа"),objectState);
    form.addRow(QObject::tr("Условия (JSON)"),conditions);
    form.addRow(QObject::tr("Audio Source"),enable);
    form.addRow(error);
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    form.addRow(&buttons);
    for (const auto& [key,label] : kinds) kind->addItem(QObject::tr(label),QString::fromLatin1(key));
    const auto available=moduleActions(project.data);
    for (const auto* entry:available)
        kind->addItem(title(project,std::string(entry->id)),QString::fromUtf8(entry->id.data(),qsizetype(entry->id.size())));
    const auto oldKind=action.value("type",std::string{"start_novel"});
    kind->setCurrentIndex(std::max(0,kind->findData(string(oldKind))));
    const auto game=variableDefaults(project.data);
    const auto scene=variableDefaults(document.data);
    const auto existing=action.value("variable",Json{});
    const auto initialTarget=action.value("target",std::string{});
    spawn->setText(string(action.value("spawn",std::string{})));
    event->setText(string(action.value("event",std::string{})));
    if (action.contains("payload")) payload->setText(string(action.at("payload").dump()));
    objectState->setText(string(action.value("state",action.value("clip",std::string{}))));
    if (action.contains("when")) conditions->setText(string(action.at("when").dump()));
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
        } catch (const std::exception& failure) { error->setText(studioDiagnostic(failure.what())); }
    };
    QObject::connect(target,&QComboBox::activated,&dialog,[&]{ refreshMaps(); });
    const auto refresh=[&]{
        const auto selectedKind=kind->currentData().toString().toStdString();
        const bool usesVariable=variableAction(selectedKind);
        const bool quest=selectedKind=="quest.signal";
        const bool pair=selectedKind=="set_time" || selectedKind=="teleport";
        const bool wait=selectedKind=="wait";
        form.setRowVisible(target,!usesVariable && !quest && !pair && !wait);
        form.setRowVisible(variableField,usesVariable);
        form.setRowVisible(map,selectedKind=="load_scene");
        form.setRowVisible(spawn,selectedKind=="load_scene");
        form.setRowVisible(value,selectedKind=="set_variable" || pair || wait);
        form.setRowVisible(event,selectedKind=="script_event" || quest);
        form.setRowVisible(payload,selectedKind=="script_event");
        form.setRowVisible(objectState,selectedKind=="set_state" || selectedKind=="play_animation");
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
        } else if (quest) event->setText(string(action.value("target",std::string{})));
        else if (wait) {
            value->setPlaceholderText(QObject::tr("Секунды"));
            value->setText(oldKind=="wait"?string(action.at("seconds").dump()):QStringLiteral("0.5"));
        }
        else if (pair) {
            const auto time=selectedKind=="set_time";
            value->setPlaceholderText(time?QStringLiteral("[day, seconds]"):QStringLiteral("[x, y]"));
            if (selectedKind==oldKind)
                value->setText(string(Json::array({action.at(time?"day":"x"),action.at(time?"seconds":"y")}).dump()));
            else value->clear();
        } else if (selectedKind=="load_scene") {
            for (const auto& [id,file] : project.data.at("scenes").items()) target->addItem(string(id),string(id));
        } else if (std::ranges::any_of(available,[&](const auto* entry){ return entry->id==selectedKind; })) {
            for (const auto& [id,label]:moduleActionTargets(project.data,selectedKind))
                target->addItem(string(label),string(id));
        } else {
            const auto collect=[&](auto& self,const Json& nodes) -> void {
                for (const auto& node : nodes) {
                    const auto type=sceneObjectType(node);
                    bool matches=selectedKind=="start_novel"?type=="VisualNovel":
                        selectedKind=="toggle_light"?type=="Light2D" || type=="Light" || node.contains("lightSource"):
                        node.contains("audioSource");
                    if (selectedKind=="script_event") {
                        const auto script=node.value("script",Json::object());
                        matches=script.value("mode",std::string{})=="gameplay" && script.value("enabled",true) &&
                            !script.value("asset",std::string{}).empty();
                    } else if (selectedKind=="set_state") matches=node.contains("states");
                    else if (selectedKind=="play_animation") matches=node.contains("animation") ||
                        std::ranges::any_of(node.value("states",Json::array()),[](const auto& state){
                            return state.contains("animation") && state.at("animation").is_object();
                        });
                    else if (canvasAction(selectedKind)) {
                        matches=false;
                        if (type=="Interface" && node.value("enabled",true)) try {
                            const auto file=project.asset(node.at("asset"));
                            matches=file.extension()==".ui" && uiDocument(file,UiRole::Rpg).version==2;
                        } catch (const std::exception&) {}
                    }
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
            if (conditions->text().trimmed().isEmpty()) edited.erase("when");
            else {
                edited["when"]=Json::parse(conditions->text().toStdString());
                validateInteractionConditions(edited.at("when"));
            }
            if (variableAction(type)) {
                if (variableField->currentIndex()<0) throw std::runtime_error("Выберите переменную");
                edited["variable"]=Json::parse(variableField->currentData().toString().toStdString());
                if (type=="set_variable") edited["value"]=Json::parse(value->text().toStdString());
            } else if (type=="quest.signal") {
                const auto signal=event->text().trimmed().toStdString();
                if (signal.empty()) throw std::runtime_error("Введите имя события");
                edited["target"]=signal;
            } else if (type=="wait") {
                edited["seconds"]=Json::parse(value->text().toStdString());
                if (!edited["seconds"].is_number() || !(edited["seconds"]>0. && edited["seconds"]<=600.))
                    throw std::runtime_error("Укажите задержку от 0 до 600 секунд");
            } else if (type=="set_time" || type=="teleport") {
                const auto pair=Json::parse(value->text().toStdString());
                if (!pair.is_array() || pair.size()!=2) throw std::runtime_error("Укажите два значения в массиве JSON");
                const auto time=type=="set_time";
                edited[time?"day":"x"]=pair.at(0);
                edited[time?"seconds":"y"]=pair.at(1);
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
                if (type=="script_event") {
                    if (event->text().trimmed().isEmpty()) throw std::runtime_error("Введите имя события");
                    edited["event"]=event->text().trimmed().toStdString();
                    if (payload->text().trimmed().isEmpty()) edited.erase("payload");
                    else edited["payload"]=Json::parse(payload->text().toStdString());
                }
                if (type=="set_state") {
                    const auto state=objectState->text().trimmed().toStdString();
                    const auto* object=findNode(document.data.at("objects"),edited.at("target").get_ref<const std::string&>());
                    if (!object) throw std::runtime_error("Выберите объект состояния");
                    applyObjectState(*object,state);
                    edited["state"]=state;
                }
                if (type=="play_animation") {
                    if (objectState->text().trimmed().isEmpty()) throw std::runtime_error("Введите ID клипа");
                    edited["clip"]=objectState->text().trimmed().toStdString();
                }
            }
            action=std::move(edited);
            dialog.accept();
        } catch (const std::exception& failure) { error->setText(studioDiagnostic(failure.what())); }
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
        } catch (const std::exception& failure) { error.setText(studioDiagnostic(failure.what())); }
    });
    populate(0);
    if (dialog.exec()!=QDialog::Accepted) return std::nullopt;
    return edited;
}

}
