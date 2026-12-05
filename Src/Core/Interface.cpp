#include "Core/Interface.hpp"
#include "Core/Project.hpp"

#include <libxml/tree.h>
#include <libxml/parser.h>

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
    xmlChar* raw=nullptr;
    int length=0;
    xmlDocDumpFormatMemoryEnc(doc.get(),&raw,&length,"UTF-8",1);
    if (!raw) throw std::runtime_error("Could not serialize RML");
    std::string contents(reinterpret_cast<const char*>(raw),length);
    xmlFree(raw);
    writeText(file,contents);
}
}
