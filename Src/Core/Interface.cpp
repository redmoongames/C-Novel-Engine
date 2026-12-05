#include "Core/Interface.hpp"
#include "Core/Project.hpp"

#include <libxml/tree.h>
#include <libxml/parser.h>

#include <charconv>
#include <cmath>
#include <memory>
#include <stdexcept>

namespace cn {
namespace {
using XmlDocument = std::unique_ptr<xmlDoc,decltype(&xmlFreeDoc)>;

XmlDocument read(const fs::path& path) {
    XmlDocument document(xmlReadFile(path.string().c_str(),nullptr,XML_PARSE_NONET),xmlFreeDoc);
    if (!document) throw std::runtime_error("Invalid RML: "+path.string());
    return document;
}

std::string value(xmlChar* raw) {
    if (!raw) return {};
    std::string text(reinterpret_cast<const char*>(raw));
    xmlFree(raw);
    return text;
}

std::string attr(xmlNode* node,const char* key) { return value(xmlGetProp(node,BAD_CAST key)); }

float coordinate(xmlNode* node,const char* key,float fallback) {
    const auto text=attr(node,key);
    return text.empty()?fallback:std::stof(text);
}

template<class Visitor>
void forElements(xmlNode* node,const Visitor& visit) {
    for (;node;node=node->next) {
        if (node->type!=XML_ELEMENT_NODE) continue;
        const std::string_view tag(reinterpret_cast<const char*>(node->name));
        if (tag=="button" || tag=="h1" || tag=="p" || tag=="div" || tag=="img") visit(node,tag);
        forElements(node->children,visit);
    }
}

bool editableText(xmlNode* node,std::string_view tag) {
    if (tag=="div" || tag=="img") return false;
    for (auto* child=node->children;child;child=child->next)
        if (child->type==XML_ELEMENT_NODE) return false;
    return true;
}

void save(const XmlDocument& doc,const fs::path& file) {
    xmlChar* raw=nullptr;
    int length=0;
    xmlDocDumpFormatMemoryEnc(doc.get(),&raw,&length,"UTF-8",1);
    if (!raw) throw std::runtime_error("Could not serialize RML");
    std::string contents(reinterpret_cast<const char*>(raw),length);
    xmlFree(raw);
    writeText(file,contents);
}

const char* attribute(const std::string& event) {
    if (event=="on_click") return "onclick";
    if (event=="on_hover") return "onmouseover";
    if (event=="on_down") return "onmousedown";
    if (event=="on_up") return "onmouseup";
    throw std::runtime_error("Unknown button event");
}

template<class Visitor>
void forButtons(xmlNode* node, const Visitor& visit) {
    for (;node;node=node->next) {
        if (node->type!=XML_ELEMENT_NODE) continue;
        if (xmlStrEqual(node->name,BAD_CAST "button")) {
            auto id=value(xmlGetProp(node,BAD_CAST "id"));
            if (!id.empty()) visit(node,id);
        }
        forButtons(node->children,visit);
    }
}

xmlNode* byId(const XmlDocument& document,const std::string& key) {
    xmlNode* result=nullptr;
    forButtons(xmlDocGetRootElement(document.get()),[&](xmlNode* node,const std::string& id){
        if (id!=key) return;
        if (result) throw std::runtime_error("Duplicate button ID: "+id);
        result=node;
    });
    if (!result) throw std::runtime_error("Unknown button: "+key);
    return result;
}
}

std::vector<InterfaceElement> interfaceElements(const fs::path& file) {
    const auto doc=read(file);
    std::vector<InterfaceElement> result;
    forElements(xmlDocGetRootElement(doc.get()),[&](xmlNode* node,std::string_view tag){
        InterfaceElement element{attr(node,"id"),std::string(tag),
            tag=="img"?attr(node,"src"):value(xmlNodeGetContent(node)),attr(node,"onclick"),
            attr(node,"onmouseover"),attr(node,"onmousedown"),attr(node,"onmouseup"),
            {coordinate(node,"x",0),coordinate(node,"y",0),coordinate(node,"width",160),coordinate(node,"height",24)},
            {},editableText(node,tag)};
        const auto color=attr(node,"background");
        if (!color.empty()) {
            if (color.size()!=9 || color.front()!='#') throw std::runtime_error("Expected #RRGGBBAA for RML background");
            std::uint32_t integer=0;
            const auto end=color.data()+color.size();
            const auto parsed=std::from_chars(color.data()+1,end,integer,16);
            if (parsed.ec!=std::errc{} || parsed.ptr!=end) throw std::runtime_error("Invalid RML background color");
            element.background=std::array<std::uint8_t,4>{std::uint8_t(integer>>24),std::uint8_t(integer>>16),
                                                        std::uint8_t(integer>>8),std::uint8_t(integer)};
        }
        result.push_back(std::move(element));
    });
    return result;
}

void setInterfaceElement(const fs::path& file,std::size_t index,const InterfaceElement& element) {
    const auto doc=read(file);
    xmlNode* match=nullptr;
    std::size_t current=0;
    forElements(xmlDocGetRootElement(doc.get()),[&](xmlNode* node,std::string_view tag){
        if (current++==index && tag==element.tag && attr(node,"id")==element.id) match=node;
    });
    if (!match) throw std::runtime_error("The UI element changed on disk");
    constexpr std::array keys{"x","y","width","height"};
    for (std::size_t offset=0;offset<keys.size();++offset) {
        const auto coordinate=element.bounds[offset];
        if (!std::isfinite(coordinate) || std::abs(coordinate)>100000 || (offset>=2 && coordinate<=0))
            throw std::runtime_error("Некорректные координаты или размер элемента");
        xmlSetProp(match,BAD_CAST keys[offset],BAD_CAST std::to_string(coordinate).c_str());
    }
    if (editableText(match,element.tag)) {
        xmlNodeSetContent(match,nullptr);
        xmlAddChild(match,xmlNewText(BAD_CAST element.text.c_str()));
    }
    save(doc,file);
}

std::vector<InterfaceButton> interfaceButtons(const fs::path& file) {
    std::vector<InterfaceButton> buttons;
    const auto doc=read(file);
    forButtons(xmlDocGetRootElement(doc.get()),[&](xmlNode* node,const std::string& id){
        buttons.push_back({id,value(xmlNodeGetContent(node))});
    });
    return buttons;
}

std::string interfaceAction(const fs::path& file,const std::string& id,const std::string& event) {
    const auto doc=read(file);
    return value(xmlGetProp(byId(doc,id),BAD_CAST attribute(event)));
}

void setInterfaceAction(const fs::path& file,const std::string& id,const std::string& event,const std::string& action) {
    const auto doc=read(file);
    auto* node=byId(doc,id);
    if (action.empty()) xmlUnsetProp(node,BAD_CAST attribute(event));
    else xmlSetProp(node,BAD_CAST attribute(event),BAD_CAST action.c_str());
    save(doc,file);
}
}
