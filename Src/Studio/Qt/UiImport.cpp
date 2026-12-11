#include "Studio/Qt/UiImport.hpp"
#include "Core/Interface.hpp"
#include "Core/GameScreen.hpp"
#include "Core/ProjectPreparation.hpp"
#include "Studio/Qt/AssetFileHistory.hpp"
#include "Studio/Qt/AssetEditor.hpp"
#include "Studio/Qt/StudioWindow.hpp"
#include "Studio/Qt/StudioStartup.hpp"
#include "Studio/Qt/Workspace.hpp"

#include <QBuffer>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDomDocument>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QInputDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QLockFile>
#include <QLabel>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QXmlStreamWriter>

#include <cmath>
#include <regex>
#include <set>
#include <sstream>

namespace cn::studio::qt {
namespace {

QString string(std::string_view value) {
    return QString::fromUtf8(value.data(),static_cast<qsizetype>(value.size()));
}

bool identifier(const std::string& value) {
    static const std::regex syntax("[a-z][a-z0-9-]{0,62}");
    return std::regex_match(value,syntax);
}

qreal number(const Json& value,const char* key,qreal fallback=0,qreal minimum=0,qreal maximum=8192) {
    const auto result=value.value(key,fallback);
    if (!std::isfinite(result) || result<minimum || result>maximum)
        throw std::runtime_error(std::string("Invalid UI import value: ")+key);
    return result;
}

std::string pixels(qreal value) { return QString::number(value,'f',2).toStdString()+"dp"; }

std::string color(const std::string& value) {
    static const std::regex hex("#[0-9a-fA-F]{6}([0-9a-fA-F]{2})?");
    if (!std::regex_match(value,hex)) throw std::runtime_error("Use #RRGGBB or #RRGGBBAA in UI import colors");
    return value;
}

std::string textValue(const Json& value,const char* key,const std::string& fallback={}) {
    const auto result=value.value(key,fallback);
    if (result.size()>16384 || result.find('\0')!=std::string::npos)
        throw std::runtime_error(std::string("Invalid UI import text: ")+key);
    return result;
}

void attribute(QXmlStreamWriter& xml,const char* name,const std::string& value) {
    if (!value.empty()) xml.writeAttribute(QString::fromLatin1(name),string(value));
}

struct Image {
    QByteArray bytes;
    QSize size;
};

Image png(const Json& value) {
    const auto& encoded=value.get_ref<const std::string&>();
    if (encoded.size()>16*1024*1024) throw std::runtime_error("UI import PNG is too large");
    auto decoded=QByteArray::fromBase64Encoding(QByteArray::fromStdString(encoded),QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) throw std::runtime_error("Invalid base64 for UI import PNG");
    QBuffer buffer(&decoded.decoded);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer,"PNG");
    const auto size=reader.size();
    if (!size.isValid() || size.width()>4096 || size.height()>4096 || reader.read().isNull())
        throw std::runtime_error("UI import requires a readable PNG up to 4096 × 4096");
    return {std::move(decoded.decoded),size};
}

std::array<int,4> sides(const Json& value,const char* name) {
    if (!value.is_array() || value.size()!=4)
        throw std::runtime_error(std::string("UI import requires four values for ")+name);
    std::array<int,4> result;
    for (std::size_t i=0;i<result.size();++i) {
        if (!value[i].is_number_integer() || value[i]<0 || value[i]>16384)
            throw std::runtime_error(std::string("Invalid UI import value for ")+name);
        result[i]=value[i].get<int>();
    }
    return result;
}

std::string numbers(const std::array<int,4>& values) {
    return std::to_string(values[0])+" "+std::to_string(values[1])+" "+
           std::to_string(values[2])+" "+std::to_string(values[3]);
}

class Converter {
public:
    Converter(const Json& package,std::string directory,const Json& actions)
        :package_(package),directory_(std::move(directory)),actions_(actions),xml_(&markup_) {
        if (!identifier(directory_) || !actions_.is_object())
            throw std::runtime_error("Use a lowercase UI folder ID and an object of button actions");
    }

    UiImport convert() {
        if (package_.at("format")!="cnovel-ui" || package_.at("version")!=1)
            throw std::runtime_error("Choose a C-Novel UI package with version 1");
        output_.title=textValue(package_,"title",directory_);
        const auto source=package_.value("source",Json::object());
        output_.report={{"source",source},{"issues",Json::array()},{"nodes",Json::array()}};
        if (package_.contains("issues")) {
            const auto& issues=package_.at("issues");
            if (!issues.is_array() || issues.size()>512) throw std::runtime_error("Invalid UI import diagnostics");
            for (const auto& issue:issues)
                warning(textValue(issue,"node"),textValue(issue,"message"),"source.unsupported");
        }
        const auto images=package_.value("images",Json::object());
        if (!images.is_object() || images.size()>128) throw std::runtime_error("Invalid UI import images");
        std::size_t imageBytes=0;
        for (const auto& [id,data]:images.items()) {
            if (!identifier(id)) throw std::runtime_error("Invalid UI import image ID: "+id);
            auto image=png(data);
            imageBytes+=static_cast<std::size_t>(image.bytes.size());
            if (imageBytes>32*1024*1024) throw std::runtime_error("UI import images exceed 32 MB");
            images_.emplace(id,image.size);
            output_.files.emplace(id+".png",image.bytes.toStdString());
        }
        const auto role=package_.value("role",std::string{"rpg"});
        const auto input=package_.value("input",std::string{"modal"});
        model_=package_.value("model",false);
        if (input!="modal" && input!="overlay") throw std::runtime_error("Choose modal or overlay UI input");
        const auto focus=textValue(package_,"focus");
        xml_.setAutoFormatting(true);
        xml_.writeStartElement(QStringLiteral("rml"));
        attribute(xml_,"version","2");
        attribute(xml_,"role",role);
        attribute(xml_,"input",input);
        attribute(xml_,"focus",focus);
        xml_.writeStartElement(QStringLiteral("head"));
        xml_.writeTextElement(QStringLiteral("title"),string(output_.title));
        xml_.writeEmptyElement(QStringLiteral("link"));
        attribute(xml_,"type","text/rcss");
        attribute(xml_,"href","screen.rcss");
        xml_.writeEndElement();
        xml_.writeStartElement(QStringLiteral("body"));
        if (model_) attribute(xml_,"data-model","ui");
        if (package_.at("root").at("kind")!="panel") throw std::runtime_error("UI import root must be a panel");
        writeNode(package_.at("root"),"column",0,0);
        xml_.writeEndElement();
        xml_.writeEndElement();
        for (const auto& [id,action]:actions_.items())
            if (!buttons_.contains(id)) throw std::runtime_error("Unknown button in UI import actions: "+id);
        if (!focus.empty() && !buttons_.contains(focus)) throw std::runtime_error("Unknown initial focus button: "+focus);
        const auto layout=markup_.toStdString()+'\n';
        uiDocument("screen.ui",layout);
        output_.files.emplace("screen.ui",layout);
        if (!compact_.empty()) {
            stylesheet_<<"@media (max-width: "<<pixels(number(package_,"breakpoint",520,160,4096))<<") {\n";
            for (const auto& rule:compact_) stylesheet_<<rule;
            stylesheet_<<"}\n";
        }
        output_.files.emplace("screen.rcss",stylesheet_.str());
        if (source.value("kind",std::string{})=="figma")
            output_.files.emplace("figma-source.json",Json{{"source",source},{"markup",layout}}.dump(2)+'\n');
        return std::move(output_);
    }

private:
    void warning(const std::string& id,const std::string& message,const char* code) {
        output_.report.at("issues").push_back({{"node",id},{"message",message},{"code",code}});
    }

    void sizeRule(const Json& node,const char* axis,bool primary) {
        const auto modeKey=std::string(axis)+"Mode";
        const auto mode=node.value(modeKey,std::string{"hug"});
        if (mode=="fixed") stylesheet_<<"  "<<axis<<": "<<pixels(number(node,axis,0,1))<<";\n";
        else if (mode=="fill") {
            if (primary) stylesheet_<<"  flex-grow: 1;\n";
            else stylesheet_<<"  align-self: stretch;\n";
        } else if (mode!="hug") throw std::runtime_error("Unknown UI import size mode: "+mode);
    }

    std::string style(const Json& node,const std::string& id,const std::string& parent,qreal precedingGap,std::size_t depth) {
        const auto kind=node.at("kind").get<std::string>();
        const auto layout=node.value("layout",std::string{"column"});
        if (layout!="row" && layout!="column") throw std::runtime_error("Choose row or column UI layout");
        stylesheet_<<".cne-import-node.import-"<<id<<" {\n";
        if (kind=="panel") {
            stylesheet_<<"  display: flex;\n  flex-direction: "<<layout<<";\n";
            for (const auto& [key,property]:std::array<std::pair<const char*,const char*>,2>{{
                    {"align","align-items"},{"justify","justify-content"}}}) {
                const auto value=textValue(node,key);
                if (value.empty()) continue;
                if (value!="center" && value!="flex-start" && value!="flex-end" && value!="stretch" && value!="space-between")
                    throw std::runtime_error("Invalid alignment on UI import node "+id);
                stylesheet_<<"  "<<property<<": "<<value<<";\n";
            }
        }
        if (!depth) stylesheet_<<"  flex-grow: 1;\n  align-self: stretch;\n";
        else {
            sizeRule(node,"width",parent=="row");
            sizeRule(node,"height",parent=="column");
            if (precedingGap>0)
                stylesheet_<<(parent=="row"?"  margin-left: ":"  margin-top: ")<<pixels(precedingGap)<<";\n";
        }
        const auto& appearance=node.value("style",Json::object());
        if (!appearance.is_object()) throw std::runtime_error("Invalid UI import style");
        for (const auto* key:{"background-color","color"}) {
            if (appearance.contains(key)) stylesheet_<<"  "<<key<<": "<<color(appearance.at(key).get<std::string>())<<";\n";
        }
        for (const auto* key:{"border-radius","font-size","min-width","min-height"}) {
            if (appearance.contains(key)) stylesheet_<<"  "<<key<<": "<<pixels(number(appearance,key))<<";\n";
        }
        if (appearance.contains("padding")) {
            stylesheet_<<"  padding:";
            for (const auto value:sides(appearance.at("padding"),"padding")) stylesheet_<<' '<<pixels(value);
            stylesheet_<<";\n";
        }
        if (appearance.contains("fontFamily") && appearance.at("fontFamily")!="cnovel")
            warning(id,"Using the project default font for "+textValue(appearance,"fontFamily"),"font.fallback");
        if (appearance.contains("textAlign")) {
            const auto value=textValue(appearance,"textAlign");
            if (value!="left" && value!="center" && value!="right") throw std::runtime_error("Invalid UI import text alignment");
            stylesheet_<<"  text-align: "<<value<<";\n";
        }
        if (node.contains("position")) {
            if (kind!="image") throw std::runtime_error("Use absolute positioning only for decorative UI import images");
            stylesheet_<<"  position: absolute;\n";
            for (const auto* key:{"left","right","top","bottom"})
                if (node.at("position").contains(key)) stylesheet_<<"  "<<key<<": "<<pixels(number(node.at("position"),key,0,-8192))<<";\n";
        }
        if (node.value("scroll",false)) stylesheet_<<"  overflow-y: auto;\n  min-height: 0;\n";
        stylesheet_<<"}\n";
        if (node.contains("compact")) {
            const auto& compact=node.at("compact");
            if (!compact.is_object()) throw std::runtime_error("Invalid compact layout for "+id);
            std::string rule="  .cne-import-node.import-"+id+" {\n";
            const auto compactLayout=textValue(compact,"layout");
            if (!compactLayout.empty()) {
                if (compactLayout!="row" && compactLayout!="column") throw std::runtime_error("Invalid compact layout for "+id);
                rule+="    flex-direction: "+compactLayout+";\n";
            }
            for (const auto* key:{"width","max-width","height","max-height","font-size","margin-top","margin-left"})
                if (compact.contains(key)) {
                    const auto value=compact.at(key);
                    const auto rendered=value=="auto" || value=="100%"?value.get<std::string>():pixels(number(compact,key));
                    rule+="    "+std::string(key)+": "+rendered+";\n";
                }
            compact_.push_back(rule+"  }\n");
        }
        return layout;
    }

    std::string binding(const Json& node,const char* key,const std::string& id) {
        static const std::regex path("[a-z][a-z0-9_]*(\\.[a-z][a-z0-9_]*){0,6}");
        const auto value=textValue(node,key);
        if (!value.empty() && (!model_ || !std::regex_match(value,path)))
            throw std::runtime_error("Invalid UI import data binding on "+id+": "+key);
        return value;
    }

    void artwork(const Json& node,const std::string& id) {
        const auto image=textValue(node,"image");
        if (image.empty()) {
            if (node.contains("slices") || node.contains("region")) throw std::runtime_error("UI import slices and region need an image");
            return;
        }
        const auto found=images_.find(image);
        if (found==images_.end()) throw std::runtime_error("Missing UI import image for "+id+": "+image);
        attribute(xml_,"data-cn-image","Assets/UI/"+directory_+'/'+image+".png");
        auto width=found->second.width();
        auto height=found->second.height();
        if (node.contains("region")) {
            const auto region=sides(node.at("region"),"region");
            if (region[2]<1 || region[3]<1 || region[0]+region[2]>width || region[1]+region[3]>height)
                throw std::runtime_error("UI import atlas region falls outside "+image);
            width=region[2];
            height=region[3];
            attribute(xml_,"data-cn-region",numbers(region));
        }
        if (node.contains("slices")) {
            const auto split=sides(node.at("slices"),"slices");
            if (split[0]+split[2]>=height || split[1]+split[3]>=width)
                throw std::runtime_error("UI import 9-slice must leave a center in "+image);
            attribute(xml_,"data-cn-slices",numbers(split));
        }
        const auto sampling=node.value("sampling",std::string{"linear"});
        if (sampling!="linear" && sampling!="nearest") throw std::runtime_error("Invalid UI import image sampling");
        attribute(xml_,"data-cn-sampling",sampling);
    }

    void writeNode(const Json& node,const std::string& parent,qreal precedingGap,std::size_t depth) {
        if (depth>48 || ids_.size()>=512) throw std::runtime_error("UI import exceeds 512 nodes or 48 nesting levels");
        const auto id=node.at("id").get<std::string>();
        if (!identifier(id) || !ids_.insert(id).second) throw std::runtime_error("Invalid or repeated UI node ID: "+id);
        const auto kind=node.at("kind").get<std::string>();
        if (kind!="panel" && kind!="label" && kind!="button" && kind!="image")
            throw std::runtime_error("Unknown UI import node kind: "+kind);
        const auto name=textValue(node,"name",id);
        output_.report.at("nodes").push_back({{"id",id},{"name",name},{"source",textValue(node,"sourceId")},{"kind",kind}});
        const auto layout=style(node,id,parent,precedingGap,depth);
        xml_.writeStartElement(kind=="button"?QStringLiteral("button"):kind=="label"?QStringLiteral("p"):QStringLiteral("div"));
        attribute(xml_,"id",id);
        attribute(xml_,"class","cne-import-node import-"+id);
        attribute(xml_,"data-cn-editor-name",name);
        attribute(xml_,"data-cn-import-id",textValue(node,"sourceId"));
        attribute(xml_,"data-loc",textValue(node,"localization"));
        attribute(xml_,"data-if",binding(node,"visibleWhen",id));
        const auto each=binding(node,"repeat",id);
        if (!each.empty()) {
            const auto item=binding(node,"item",id);
            if (item.empty() || item.find('.')!=std::string::npos) throw std::runtime_error("UI import repeat needs an item name on "+id);
            attribute(xml_,"data-for",item+" : "+each);
        }
        if (node.value("scroll",false)) {
            attribute(xml_,"data-cn-scroll","true");
            attribute(xml_,"data-keyboard-scroll","true");
        }
        artwork(node,id);
        if (kind=="button") {
            buttons_.insert(id);
            const auto action=textValue(actions_,id.c_str(),textValue(node,"action"));
            const auto choice=binding(node,"choiceIndex",id);
            if (action.find_first_of("\r\n")!=std::string::npos) throw std::runtime_error("Invalid action for "+id);
            if (action.empty() && choice.empty()) warning(id,"Assign a game action to this button","action.unassigned");
            if (!action.empty() && !choice.empty()) throw std::runtime_error("Choose one action for "+id);
            if (!choice.empty()) attribute(xml_,"data-event-click","choose("+choice+")");
            attribute(xml_,"data-action",action);
        }
        const auto children=node.value("children",Json::array());
        if (!children.is_array() || (kind!="panel" && !children.empty()))
            throw std::runtime_error("Only UI import panels accept children: "+id);
        const auto textBinding=binding(node,"textBinding",id);
        xml_.writeCharacters(string(textBinding.empty()?textValue(node,"text"):"{{ "+textBinding+" }}"));
        auto gap=0.;
        for (const auto& child:children) {
            writeNode(child,layout,gap,depth+1);
            gap=number(node,"gap");
        }
        xml_.writeEndElement();
    }

    const Json& package_;
    std::string directory_;
    const Json& actions_;
    UiImport output_;
    std::map<std::string,QSize> images_;
    std::set<std::string> ids_,buttons_;
    std::vector<std::string> compact_;
    bool model_=false;
    QString markup_;
    QXmlStreamWriter xml_;
    std::ostringstream stylesheet_{
        "body { width: 100%; height: 100%; margin: 0; display: flex; flex-direction: column; font-family: cnovel; color: #ffffff; }\n"
        ".cne-import-node { box-sizing: border-box; }\n"
        "button { tab-index: auto; }\nbutton:focus { border: 1dp #ffffff; }\n",std::ios::ate};
};

using ImportedNodes=std::map<std::string,QDomElement>;

ImportedNodes importedNodes(const std::string& markup) {
    QDomDocument doc;
    if (!doc.setContent(string(markup))) throw std::runtime_error("The previous UI document must contain valid XML");
    ImportedNodes result;
    const auto visit=[&](auto& self,const QDomElement& node)->void {
        const auto id=node.attribute("data-cn-import-id");
        if (!id.isEmpty()) result.try_emplace(id.toStdString(),node);
        for (auto child=node.firstChildElement();!child.isNull();child=child.nextSiblingElement()) self(self,child);
    };
    visit(visit,doc.documentElement());
    return result;
}

Json selectBranch(const Json& item,std::set<std::string>& requested,bool keep,int depth=0) {
    if (depth>48) throw std::runtime_error("UI import exceeds 48 nesting levels");
    const auto id=textValue(item,"sourceId");
    if (requested.erase(id)) keep=true;
    auto children=Json::array();
    if (item.contains("children")) for (const auto& child:item.at("children")) {
        auto selected=selectBranch(child,requested,keep,depth+1);
        if (!selected.is_null()) children.push_back(std::move(selected));
    }
    if (!keep && children.empty()) return nullptr;
    auto copy=item;
    if (copy.contains("children")) copy["children"]=std::move(children);
    return copy;
}

void carryAuthoredProperties(UiImport& imported,const ImportedNodes& current,const ImportedNodes& baseline) {
    QDomDocument doc;
    if (!doc.setContent(string(imported.files.at("screen.ui")))) throw std::runtime_error("The new UI document is invalid");
    const auto visit=[&](auto& self,QDomElement node)->void {
        const auto id=node.attribute("data-cn-import-id").toStdString();
        const auto previous=current.find(id);
        const auto original=baseline.find(id);
        if (previous!=current.end() && previous->second.tagName()==node.tagName()) {
            const auto part=previous->second;
            for (const auto* key:{"data-action","data-event-click","data-key","aria-label","data-loc"})
                if (!node.hasAttribute(key) && part.hasAttribute(key)) node.setAttribute(key,part.attribute(key));
            if (original!=baseline.end()) {
                for (const auto* key:{"style","data-cn-editor-name","data-cn-enabled","data-if"}) {
                    if (part.attribute(key)==original->second.attribute(key)) continue;
                    if (part.hasAttribute(key)) node.setAttribute(key,part.attribute(key));
                    else node.removeAttribute(key);
                }
                if ((node.tagName()=="p" || node.tagName()=="button") && part.firstChildElement().isNull() &&
                    part.text()!=original->second.text()) {
                    while (!node.firstChild().isNull()) node.removeChild(node.firstChild());
                    node.appendChild(doc.createTextNode(part.text()));
                }
            }
        }
        for (auto child=node.firstChildElement();!child.isNull();child=child.nextSiblingElement()) self(self,child);
    };
    visit(visit,doc.documentElement());
    auto& style=imported.files.at("screen.ui");
    style=doc.toString(2).toStdString();
    uiDocument("screen.ui",style);
    const auto merged=importedNodes(style);
    auto& issues=imported.report.at("issues");
    std::erase_if(issues.get_ref<Json::array_t&>(),[&](const Json& issue){
        if (issue.at("code")!="action.unassigned") return false;
        return std::ranges::any_of(merged,[&](const auto& part){
            const auto& node=part.second;
            return node.attribute("id")==string(issue.at("node").get<std::string>()) &&
                   (node.hasAttribute("data-action") || node.hasAttribute("data-event-click"));
        });
    });
}

Json importPreviews(const UiImport& imported,const std::string& directory,const Project& project,const Json& nodes) {
    QTemporaryDir stage;
    if (!stage.isValid()) throw std::runtime_error("Cannot create a temporary UI preview");
    const auto root=fs::path(stage.path().toStdU16String());
    const auto folder=root/"Assets"/"UI"/directory;
    fs::create_directories(folder);
    for (const auto& [name,bytes]:imported.files) writeText(folder/name,bytes);
    auto frames=Json::array();
    for (const auto size:{QSize(960,540),QSize(390,640)}) {
        std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
            SDL_CreateSurface(size.width(),size.height(),SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface);
        std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> renderer(
            surface?SDL_CreateSoftwareRenderer(surface.get()):nullptr,SDL_DestroyRenderer);
        if (!renderer) throw std::runtime_error(SDL_GetError());
        SDL_SetRenderDrawColor(renderer.get(),29,33,40,255);
        SDL_RenderClear(renderer.get());
        ResponsiveUi ui(renderer.get(),root,resourceRoot()/"Fonts/UI");
        ui.setLanguage(project.language());
        const auto translations=uiTranslations(project.root(),project.language());
        ui.setTranslations([&](const std::string& key){ return translations.value(key,key); });
        UiState sample;
        sample.title=project.name();
        sample.speaker="Герой";
        sample.text="Пример длинной реплики. Проверьте перенос текста и доступность вариантов ответа на узком экране.";
        sample.choices={{0,"Продолжить"},{1,"Вернуться"}};
        sample.canContinue=true;
        ui.setState(sample);
        ui.setVariables(variableDefaults(project.data),Json::object());
        ui.open("import",uiDocument(folder/"screen.ui"));
        ui.render(size.width(),size.height(),1.f);
        SDL_RenderPresent(renderer.get());
        const QImage view(static_cast<const uchar*>(surface->pixels),surface->w,surface->h,surface->pitch,QImage::Format_RGBA8888);
        QByteArray pngBytes;
        QBuffer buffer(&pngBytes);
        if (!view.scaled(480,380,Qt::KeepAspectRatio,Qt::SmoothTransformation).save(&buffer,"PNG"))
            throw std::runtime_error("Cannot encode UI import preview");
        auto boxes=Json::object();
        for (const auto& node:nodes) {
            const auto id=node.at("id").get<std::string>();
            if (const auto layout=ui.layout(id)) {
                const auto& bounds=layout->bounds;
                const auto& inner=layout->content;
                boxes[id]={{"bounds",{bounds.x,bounds.y,bounds.w,bounds.h}},
                           {"content",{inner.x,inner.y,inner.w,inner.h}}};
            }
        }
        frames.push_back({{"width",size.width()},{"height",size.height()},{"png",pngBytes.toBase64().toStdString()},
                          {"boxes",std::move(boxes)},{"issues",ui.takeDiagnostics()}});
    }
    return frames;
}

}

UiImport readUiImport(const Json& package,const std::string& directory,const Json& actions) {
    return Converter(package,directory,actions).convert();
}

Json StudioWindow::importUiPackage(const Json& options,bool plan,const std::string& confirmation,
                                   const std::string& scene,const std::string& revision) {
    if (!project_) throw std::runtime_error("Откройте проект");
    const auto directory=options.at("directory").get<std::string>();
    auto package=options.at("package");
    const auto branches=options.value("branches",std::set<std::string>{});
    if (!branches.empty()) {
        auto remaining=branches;
        auto root=selectBranch(package.at("root"),remaining,false);
        if (!remaining.empty()) throw std::runtime_error("An indicated Figma branch is missing from the new export");
        package["root"]=std::move(root);
    }
    auto imported=readUiImport(package,directory,options.value("actions",Json::object()));
    auto comparison=options.value("compareWith",std::string{});
    std::string reviewedSource;
    if (!comparison.empty()) {
        const auto previous=project_->asset(comparison);
        if (previous.extension()!=".ui" || !containsPath(project_->root()/"Assets",previous))
            throw std::runtime_error("Choose the previous imported UI document in Assets");
        const auto metadata=readJson(previous.parent_path()/"figma-source.json");
        const auto source=package.value("source",Json::object());
        if (source.value("kind",std::string{})!="figma" || source.value("node",std::string{})!=metadata.at("source").at("node"))
            throw std::runtime_error("Choose another export of the same Figma frame");
        const auto old=assetEditors_.find("asset:"+previous.lexically_relative(project_->root()).generic_string());
        reviewedSource=old==assetEditors_.end()?readText(previous):old->second->source();
        const auto current=importedNodes(reviewedSource);
        const auto baseline=importedNodes(metadata.at("markup").get<std::string>());
        auto matched=Json::array(),added=Json::array(),omitted=Json::array();
        const auto incoming=importedNodes(imported.files.at("screen.ui"));
        for (const auto& [id,node]:incoming) {
            if (current.contains(id)) matched.push_back(id);
            else added.push_back(id);
        }
        for (const auto& [id,node]:current)
            if (!incoming.contains(id)) omitted.push_back(id);
        carryAuthoredProperties(imported,current,baseline);
        imported.report["comparison"]={{"source",comparison},{"matched",matched},{"added",added},{"omitted",omitted},
                                       {"selectedBranches",branches}};
    }
    const auto parent=project_->asset("Assets/UI");
    const auto target=parent/directory;
    const auto relative=target.lexically_relative(project_->root());
    const auto context=Json::array({project_->manifest.generic_string(),scene,revision,options,reviewedSource});
    const auto token=QCryptographicHash::hash(QByteArray::fromStdString(context.dump()),QCryptographicHash::Sha256)
        .toHex().toStdString();
    auto files=Json::array();
    for (const auto& [file,contents]:imported.files) files.push_back((relative/file).generic_string());
    auto result=std::move(imported.report);
    result.update({{"ok",true},{"applied",false},{"confirmation",token},{"files",files},
                   {"title",imported.title},{"path",(relative/"screen.ui").generic_string()}});
    if (fs::exists(fs::symlink_status(target))) {
        result.update({{"ok",false},{"code","asset.conflict"},{"error","Choose an unused UI folder"}});
        return result;
    }
    const auto canvas=textValue(options,"canvas");
    Document* owner=nullptr;
    std::optional<Document::PreparedEdit> edit;
    if (!canvas.empty()) {
        if (scene.empty() || !identifier(canvas)) throw std::runtime_error("Choose a target scene and a valid Canvas ID");
        if (revision.empty()) return {{"ok",false},{"code","document.revision_required"},{"error","Read the scene revision with agent document"}};
        loadSceneTab(scene);
        owner=&documents_.at(scene).document;
        const auto actual=sceneRevision(*owner);
        if (actual!=revision || readText(owner->path)!=owner->baseRevision())
            return {{"ok",false},{"code","document.conflict"},{"error","The target scene changed"},{"revision",actual}};
        auto candidate=owner->fork();
        const auto& source=imported.files.at("screen.ui");
        ProjectEditSession::addCanvas(*project_,candidate,canvas,imported.title,result.at("path").get<std::string>(),source);
        if (auto screen=readGameScreen(candidate.data);screen && uiDocument("screen.ui",source).role==UiRole::Rpg) {
            screen->layers.push_back({ScreenLayerKind::Canvas,canvas,{}, {}});
            candidate.data["gameScreen"]=writeGameScreen(*screen);
        }
        edit=owner->prepareReplace(std::move(candidate.data));
        result.update({{"scene",scene},{"canvas",canvas},{"revision",actual}});
    }
    if (plan) {
        if (options.value("previews",false)) result["previews"]=importPreviews(imported,directory,*project_,result.at("nodes"));
        return result;
    }
    if (confirmation!=token) {
        result.update({{"ok",false},{"code","document.conflict"},{"error","Confirm the current UI import plan"}});
        return result;
    }
    const auto lock=lockSave();
    finishPendingProjectSave();
    if (edit) {
        auto group=std::make_shared<Document::LinkedScenes>();
        group->ids={scene};
        group->origin=scene;
        owner->reserveHistoryStep(false);
        const auto folder=assetHistory_->stageFolder(parent,directory,imported.files);
        uiImportHistory_.emplace(group,folder);
        try { assetHistory_->showFolder(folder,true); }
        catch (...) {
            uiImportHistory_.erase(group);
            std::error_code cleanup;
            fs::remove_all(folder.archive.parent_path(),cleanup);
            throw;
        }
        owner->applyReplace(std::move(*edit),group);
        trackLinkedHistory(group);
        refreshLinkedScenes({scene},scene);
        result.update({{"operation",group->operation},{"revision",sceneRevision(*owner)}});
    } else assetHistory_->createFolder(parent,directory,imported.files);
    assetFilesChanged();
    openAsset(result.at("path").get<std::string>());
    result["applied"]=true;
    return result;
}

void StudioWindow::checkUiImportUndo(const AssetFileHistory::StagedFolder& folder,const std::string& scene,
                                    const Json& updated,bool saved) const {
    for (const auto& [id,editor]:assetEditors_)
        if (containsPath(folder.visible,editor->path) && editor->dirty())
            throw std::runtime_error("Save the imported UI edits before undoing the import");
    std::map<std::string,Json> disk;
    const auto check=[&](bool useDisk) {
        const auto index=projectReferenceIndex(*project_,{
            [&](const std::string& id)->const Json& {
                if (id==scene) return updated;
                const auto open=documents_.find(id);
                if (open!=documents_.end() && !useDisk) return open->second.document.data;
                if (!disk.contains(id)) disk.emplace(id,project_->readScene(id));
                return disk.at(id);
            },[&](const fs::path& path)->std::optional<std::string> {
                if (useDisk) return std::nullopt;
                const auto tab=assetEditors_.find("asset:"+path.lexically_relative(project_->root()).generic_string());
                if (tab!=assetEditors_.end() && tab->second->dirty()) return tab->second->source();
                return std::nullopt;
            }});
        for (const auto& [path,references]:index.at("assets").items()) {
            if (!containsPath(folder.visible,project_->root()/path)) continue;
            for (const auto& reference:references)
                if (!containsPath(folder.visible,project_->root()/reference.at("file").get<std::string>()))
                    throw std::runtime_error("Imported UI is in use by "+reference.at("file").get<std::string>());
        }
    };
    check(false);
    if (saved) check(true);
}

void StudioWindow::closeUiImportTabs(const fs::path& folder) {
    for (auto tab=assetEditors_.begin();tab!=assetEditors_.end();) {
        if (!containsPath(folder,tab->second->path)) { ++tab; continue; }
        if (activeAsset_==tab->second) activeAsset_=nullptr;
        workspace_->forgetTab(tab->first);
        tab=assetEditors_.erase(tab);
    }
}

void StudioWindow::importUiAsset(bool reimport) {
    if (!project_) throw std::runtime_error("Откройте проект");
    const auto file=QFileDialog::getOpenFileName(this,tr("Пакет интерфейса Figma"),{},tr("Пакет C-Novel UI (*.cnui.json)"));
    if (file.isEmpty()) return;
    const auto path=fs::path(file.toStdU16String());
    if (fs::file_size(path)>48*1024*1024) throw std::runtime_error("Пакет интерфейса больше 48 МБ");
    auto suggested=QFileInfo(file).baseName().toLower().replace(QRegularExpression("[^a-z0-9-]+"),"-");
    if (suggested.isEmpty() || suggested.front()<'a' || suggested.front()>'z') suggested.prepend("ui-");
    bool accepted=false;
    const auto directory=QInputDialog::getText(this,tr("Импорт UI"),tr("Новая папка в Assets/UI"),
                                               QLineEdit::Normal,suggested.left(63),&accepted);
    if (!accepted) return;
    Json options={{"directory",directory.toStdString()},{"package",readJson(path)},{"previews",true}};
    if (reimport) {
        const auto previous=QFileDialog::getOpenFileName(this,tr("Прежний документ UI"),
            QString::fromStdU16String((project_->root()/"Assets/UI").u16string()),tr("Документ UI (*.ui)"));
        if (previous.isEmpty()) return;
        const auto previousPath=fs::path(previous.toStdU16String());
        if (!containsPath(project_->root()/"Assets",previousPath)) throw std::runtime_error("Выберите UI из Assets");
        options["compareWith"]=previousPath.lexically_relative(project_->root()).generic_string();
        QDialog scope(this);
        scope.setWindowTitle(tr("Ветки для нового черновика"));
        auto* choices=new QVBoxLayout(&scope);
        choices->addWidget(new QLabel(tr("Выберите ветки. Пустой выбор импортирует весь фрейм."),&scope));
        auto* list=new QListWidget(&scope);
        list->setSelectionMode(QAbstractItemView::ExtendedSelection);
        choices->addWidget(list);
        const auto add=[&](auto& self,const Json& node,int depth)->void {
            if (depth>48 || list->count()>=512) throw std::runtime_error("UI import exceeds 512 branches or 48 nesting levels");
            const auto id=textValue(node,"sourceId");
            if (!id.empty()) {
                auto* item=new QListWidgetItem(QString(depth*2,' ')+string(textValue(node,"name",id)),list);
                item->setData(Qt::UserRole,string(id));
            }
            if (node.contains("children")) for (const auto& child:node.at("children")) self(self,child,depth+1);
        };
        add(add,options.at("package").at("root"),0);
        auto* scopeButtons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&scope);
        choices->addWidget(scopeButtons);
        connect(scopeButtons,&QDialogButtonBox::accepted,&scope,&QDialog::accept);
        connect(scopeButtons,&QDialogButtonBox::rejected,&scope,&QDialog::reject);
        if (scope.exec()!=QDialog::Accepted) return;
        auto selected=Json::array();
        for (const auto* item:list->selectedItems()) selected.push_back(item->data(Qt::UserRole).toString().toStdString());
        options["branches"]=std::move(selected);
    }
    const auto plan=importUiPackage(options,true,{});
    if (!plan.at("ok").get<bool>()) throw std::runtime_error(plan.at("error").get<std::string>());
    QDialog dialog(this);
    dialog.setObjectName("uiImportReview");
    dialog.setWindowTitle(tr("Импорт UI"));
    auto* layout=new QVBoxLayout(&dialog);
    auto* title=new QLabel(tr("%1 · файлов: %2 · замечаний: %3").arg(string(plan.at("title").get<std::string>()))
        .arg(plan.at("files").size()).arg(plan.at("issues").size()),&dialog);
    title->setTextFormat(Qt::PlainText);
    layout->addWidget(title);
    auto* tabs=new QTabWidget(&dialog);
    layout->addWidget(tabs);
    QStringList details;
    for (const auto& file:plan.at("files")) details.push_back(string(file.get<std::string>()));
    for (const auto& issue:plan.at("issues"))
        details.push_back(string(issue.at("node").get<std::string>()+": "+issue.at("message").get<std::string>()));
    if (plan.contains("comparison")) {
        const auto& report=plan.at("comparison");
        details.push_back(tr("Совпали: %1. Добавились: %2. Вне нового черновика: %3.")
            .arg(report.at("matched").size()).arg(report.at("added").size()).arg(report.at("omitted").size()));
    }
    for (const auto& preview:plan.at("previews")) {
        auto* frame=new QLabel(tabs);
        frame->setAlignment(Qt::AlignCenter);
        QPixmap pixmap;
        pixmap.loadFromData(QByteArray::fromBase64(QByteArray::fromStdString(preview.at("png").get<std::string>())));
        frame->setPixmap(pixmap);
        tabs->addTab(frame,QString("%1 × %2").arg(preview.at("width").get<int>()).arg(preview.at("height").get<int>()));
        for (const auto& message:preview.at("issues")) details.push_back(string(message.get<std::string>()));
    }
    auto* report=new QPlainTextEdit(details.join('\n'),tabs);
    report->setReadOnly(true);
    tabs->addTab(report,tr("Отчёт"));
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog);
    auto* attach=new QCheckBox(tr("Добавить Canvas в текущую сцену"),&dialog);
    attach->setEnabled(document_!=nullptr);
    layout->addWidget(attach);
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if (dialog.exec()!=QDialog::Accepted) return;
    const auto attachedScene=attach->isChecked()?sceneId_:std::string{};
    const auto revision=attach->isChecked()?sceneRevision(*document_):std::string{};
    if (attach->isChecked()) options["canvas"]=directory.toStdString();
    options["previews"]=false;
    const auto applicationPlan=importUiPackage(options,true,{},attachedScene,revision);
    if (!applicationPlan.at("ok").get<bool>()) throw std::runtime_error(applicationPlan.at("error").get<std::string>());
    const auto result=importUiPackage(options,false,applicationPlan.at("confirmation").get<std::string>(),attachedScene,revision);
    if (!result.at("ok").get<bool>()) throw std::runtime_error(result.at("error").get<std::string>());
}

}
