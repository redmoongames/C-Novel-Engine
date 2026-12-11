#include "Core/Interface.hpp"
#include "Core/Project.hpp"

#include <libxml/tree.h>
#include <libxml/parser.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>

#include <unordered_map>
#include <sstream>
#include <locale>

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

const char* roleName(UiRole role) {
    switch (role) {
        case UiRole::Rpg: return "rpg";
        case UiRole::VisualNovel: return "visual-novel";
        case UiRole::Radio: return "radio";
    }
    throw std::runtime_error("Unknown UI role");
}

XmlDocument readMarkup(std::string_view source,const fs::path& file) {
    if (source.size()>std::numeric_limits<int>::max()) throw std::runtime_error("UI document is too large");
    const auto name=file.string();
    const std::unique_ptr<xmlParserCtxt,decltype(&xmlFreeParserCtxt)> parser(xmlNewParserCtxt(),xmlFreeParserCtxt);
    if (!parser) throw std::bad_alloc();
    XmlDocument doc(xmlCtxtReadMemory(parser.get(),source.data(),static_cast<int>(source.size()),
                                            name.c_str(),nullptr,XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING),xmlFreeDoc);
    if (!doc) {
        const auto* error=xmlCtxtGetLastError(parser.get());
        throw std::runtime_error(name+":"+std::to_string(error?error->line:1)+":"+std::to_string(error?error->int2:1)+
            ": "+(error && error->message?std::string(error->message):"Invalid XML"));
    }
    return doc;
}

UiDocument readUi(const XmlDocument& doc,const fs::path& file,std::string source,std::optional<UiRole> expectedRole) {
    auto* root=xmlDocGetRootElement(doc.get());
    const auto version=root?attr(root,"version"):std::string{};
    const auto prefix=file.string()+": ";
    if (!root || !xmlStrEqual(root->name,BAD_CAST "rml") || (version!="1" && version!="2"))
        throw std::runtime_error(prefix+".ui requires an <rml> root with version 1 or 2");
    const auto role=attr(root,"role");
    auto actual=UiRole::Rpg;
    if (role==roleName(UiRole::Radio)) actual=UiRole::Radio;
    else if (role==roleName(UiRole::VisualNovel)) actual=UiRole::VisualNovel;
    else if (role!=roleName(UiRole::Rpg)) throw std::runtime_error(prefix+"unknown UI role: "+role);
    if (expectedRole && *expectedRole!=actual)
        throw std::runtime_error(prefix+"expected UI role "+roleName(*expectedRole)+", found "+role);
    const auto order=attr(root,"order");
    int sort=0;
    if (!order.empty()) {
        const auto end=order.data()+order.size();
        const auto parsed=std::from_chars(order.data(),end,sort);
        if (parsed.ec!=std::errc{} || parsed.ptr!=end) throw std::runtime_error(prefix+"invalid UI order");
    }
    const auto input=attr(root,"input");
    if (!input.empty() && input!="modal" && input!="overlay")
        throw std::runtime_error(prefix+"UI input must be modal or overlay");
    if (version=="2") {
        if (doc->intSubset || doc->extSubset) throw std::runtime_error(prefix+"UI XML cannot declare a DTD");
        const auto body=[](xmlNode* head) {
            for (auto* child=head;child;child=child->next)
                if (child->type==XML_ELEMENT_NODE && xmlStrEqual(child->name,BAD_CAST "body")) return true;
            return false;
        };
        if (!body(root->children)) throw std::runtime_error(prefix+"UI document requires a <body>");
    }
    return {file,std::move(source),actual,version[0]-'0',sort,attr(root,"focus"),
            input.empty()?actual==UiRole::VisualNovel:input=="modal"};
}

float coordinate(xmlNode* node,const char* key,float fallback) {
    const auto text=attr(node,key);
    return text.empty()?fallback:std::stof(text);
}

bool layoutTag(std::string_view tag) {
    return tag=="button" || tag=="h1" || tag=="p" || tag=="div" || tag=="img";
}

template<class Visitor>
void forElements(xmlNode* node,const Visitor& visit) {
    for (;node;node=node->next) {
        if (node->type!=XML_ELEMENT_NODE) continue;
        const std::string_view tag(reinterpret_cast<const char*>(node->name));
        if (layoutTag(tag)) visit(node,tag);
        forElements(node->children,visit);
    }
}

std::string inlineText(const xmlNode* element) {
    std::string text;
    for (auto* child=element->children;child;child=child->next) {
        if (child->type==XML_ELEMENT_NODE) {
            if (!layoutTag(reinterpret_cast<const char*>(child->name))) text+=inlineText(child);
        } else if (child->type==XML_ENTITY_REF_NODE) {
            text+=value(xmlNodeGetContent(child));
        } else if (child->type==XML_TEXT_NODE || child->type==XML_CDATA_SECTION_NODE) {
            if (child->content) text+=reinterpret_cast<const char*>(child->content);
        }
    }
    if (text.find_first_not_of(" \t\n\r")==std::string::npos) text.clear();
    return text;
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

std::array<float,4> readPadding(const std::string& value) {
    if (value.empty()) return {};
    std::istringstream input(value);
    input.imbue(std::locale::classic());
    std::vector<float> edges;
    for (float edge;input>>edge;) {
        if (!std::isfinite(edge) || edge<0 || edges.size()==4) throw std::runtime_error("Invalid RML padding");
        edges.push_back(edge);
    }
    if (!input.eof() || edges.empty()) throw std::runtime_error("Invalid RML padding");
    return {edges[0],edges.size()>1?edges[1]:edges[0],edges.size()>2?edges[2]:edges[0],
            edges.size()>3?edges[3]:edges.size()>1?edges[1]:edges[0]};
}

struct LayoutNode {
    xmlNode* source;
    bool fillWidth,fillHeight;
    std::vector<std::size_t> children;
};

void placeRelative(InterfaceElement& child,const LayoutNode& layout,const InterfaceElement& parent,
                   std::optional<float> columnOffset={}) {
    const auto& [top,right,bottom,left]=parent.padding;
    const float y=columnOffset.value_or(child.bounds[1]);
    child.parentOffset={parent.bounds[0]+left,parent.bounds[1]+top+columnOffset.value_or(0.f)};
    if (layout.fillWidth) child.bounds[2]=std::max(1.f,parent.bounds[2]-left-right-child.bounds[0]);
    if (layout.fillHeight) child.bounds[3]=std::max(1.f,parent.bounds[3]-top-bottom-y);
    child.bounds[0]+=child.parentOffset[0];
    child.bounds[1]=columnOffset?child.parentOffset[1]:child.bounds[1]+child.parentOffset[1];
}

float flexNumber(xmlNode* node,const char* key,float fallback) {
    const auto number=coordinate(node,key,fallback);
    if (!std::isfinite(number) || number<0) throw std::runtime_error(std::string("Invalid RML ")+key);
    return number;
}

struct FlexItem {
    std::size_t index;
    float length,grow,shrink;
};

void shrinkFlexItems(std::vector<FlexItem>& items,float overflow) {
    while (overflow>0.f) {
        float weight=0.f;
        for (const auto& item : items) if (item.length>0.f) weight+=item.shrink;
        if (weight<=0.f) return;
        const float scale=overflow/weight;
        bool saturated=false;
        for (auto& item : items) {
            if (item.length<=0.f || item.shrink<=0.f || item.shrink*scale<item.length) continue;
            overflow-=item.length;
            item.length=0.f;
            saturated=true;
        }
        if (saturated) continue;
        for (auto& item : items) if (item.length>0.f) item.length=std::max(0.f,item.length-item.shrink*scale);
        return;
    }
}

std::pair<float,float> distributeFlex(std::string_view alignment,float remaining,std::size_t count) {
    if (remaining<=0 || !count) return {0.f,0.f};
    if (alignment=="flex-end") return {remaining,0.f};
    if (alignment=="center") return {remaining/2.f,0.f};
    if (alignment=="space-between" && count>1) return {0.f,remaining/float(count-1)};
    if (alignment=="space-around") return {remaining/(2.f*count),remaining/float(count)};
    if (alignment=="space-evenly") return {remaining/float(count+1),remaining/float(count+1)};
    return {0.f,0.f};
}

void placeFlex(std::vector<InterfaceElement>& elements,const std::vector<LayoutNode>& layouts,std::size_t index) {
    const auto& parent=elements.at(index);
    const auto& layout=layouts.at(index);
    if (layout.children.empty()) return;
    const bool column=attr(layout.source,"direction")=="column";
    const int main=column?1:0,cross=1-main;
    const auto& [top,right,bottom,left]=parent.padding;
    const std::array origin{parent.bounds[0]+left,parent.bounds[1]+top};
    const std::array available{std::max(0.f,parent.bounds[2]-left-right),std::max(0.f,parent.bounds[3]-top-bottom)};
    const float gap=flexNumber(layout.source,"gap",0.f);
    const float gaps=gap*float(layout.children.size()-1);
    std::vector<FlexItem> items;
    float used=gaps,growth=0.f;
    for (auto child : layout.children) {
        const auto& hint=layouts.at(child);
        const bool fill=column?hint.fillHeight:hint.fillWidth;
        const auto basis=attr(hint.source,"basis");
        const float length=basis.empty() || basis=="auto"?
            (fill?0.f:std::max(0.f,elements.at(child).bounds[main+2])):flexNumber(hint.source,"basis",0.f);
        const float grow=flexNumber(hint.source,"grow",fill?1.f:0.f);
        items.push_back({child,length,grow,length*flexNumber(hint.source,"shrink",1.f)});
        used+=length;
        growth+=grow;
    }
    float remaining=available[main]-used;
    if (remaining>0 && growth>0) {
        for (auto& item : items) item.length+=remaining*item.grow/growth;
    } else if (remaining<0) shrinkFlexItems(items,-remaining);
    remaining=available[main]-gaps;
    for (const auto& item : items) remaining-=item.length;
    auto [cursor,spacing]=distributeFlex(attr(layout.source,"justify"),remaining,items.size());
    const auto parentAlignment=attr(layout.source,"align-items");
    for (const auto& item : items) {
        auto& child=elements.at(item.index);
        const auto& hint=layouts.at(item.index);
        const auto self=attr(hint.source,"align-self");
        const auto& align=self.empty() || self=="auto"?parentAlignment:self;
        const float offset=child.bounds[cross];
        const float crossRoom=std::max(0.f,available[cross]-offset);
        const bool fill=column?hint.fillWidth:hint.fillHeight;
        const bool automatic=attr(hint.source,column?"width":"height").empty();
        if (fill || (align=="stretch" && automatic)) child.bounds[cross+2]=crossRoom;
        const float slack=std::max(0.f,crossRoom-child.bounds[cross+2]);
        const float alignment=align=="flex-end"?slack:align=="center"?slack/2.f:0.f;
        child.parentOffset[main]=origin[main]+cursor;
        child.parentOffset[cross]=origin[cross]+alignment;
        child.bounds[main]=child.parentOffset[main];
        child.bounds[cross]=child.parentOffset[cross]+offset;
        child.bounds[main+2]=item.length;
        cursor+=item.length+gap+spacing;
    }
}

std::vector<InterfaceElement> readElements(const XmlDocument& doc) {
    std::vector<InterfaceElement> result;
    std::vector<LayoutNode> layouts;
    std::unordered_map<const xmlNode*,std::size_t> indices;
    forElements(xmlDocGetRootElement(doc.get()),[&](xmlNode* node,std::string_view tag){
        const bool fillWidth=attr(node,"width")=="fill", fillHeight=attr(node,"height")=="fill";
        const auto align=attr(node,"align");
        const auto alignment=align=="center"?TextAlignment::Center:align=="right"?TextAlignment::Right:
            align=="left"?TextAlignment::Left:TextAlignment::Automatic;
        InterfaceElement element{attr(node,"id"),std::string(tag),
            tag=="img"?attr(node,"src"):inlineText(node),attr(node,"onclick"),
            attr(node,"onmouseover"),attr(node,"onmousedown"),attr(node,"onmouseup"),
            {coordinate(node,"x",0),coordinate(node,"y",0),fillWidth?160.f:coordinate(node,"width",160),
             fillHeight?24.f:coordinate(node,"height",24)},
            {},editableText(node,tag),{},{},attr(node,"data-loc"),alignment,readPadding(attr(node,"padding"))};
        for (auto* ancestor=node->parent;ancestor;ancestor=ancestor->parent) {
            const auto found=indices.find(ancestor);
            if (found==indices.end()) continue;
            element.parent=found->second;
            layouts.at(*element.parent).children.push_back(result.size());
            break;
        }
        indices.emplace(node,result.size());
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
        layouts.push_back({node,fillWidth,fillHeight,{}});
    });
    for (std::size_t index=0;index<layouts.size();++index) {
        const auto& layout=layouts.at(index);
        if (layout.children.empty()) continue;
        const auto mode=attr(layout.source,"layout");
        if (mode=="flex") {
            placeFlex(result,layouts,index);
            continue;
        }
        const bool column=mode=="column";
        const float gap=column?coordinate(layout.source,"gap",0.f):0.f;
        float nextY=0.f;
        for (auto child : layout.children) {
            if (!column && attr(layouts.at(child).source,"space")!="parent") continue;
            placeRelative(result.at(child),layouts.at(child),result.at(index),column?std::optional{nextY}:std::nullopt);
            if (column) nextY+=result.at(child).bounds[3]+gap;
        }
    }
    return result;
}
}

UiRole novelUiRole(std::string_view mode) {
    return mode=="overlay"?UiRole::Radio:UiRole::VisualNovel;
}

std::array<int,4> hudInsets(const Json& value) {
    if (!value.is_array() || value.size()!=4 || std::ranges::any_of(value,[](const Json& edge){
        return !edge.is_number_integer() || edge<0 || edge>4096;
    })) throw std::runtime_error("HUD safe area requires [left, top, right, bottom] from 0 to 4096 px");
    return value.get<std::array<int,4>>();
}

std::array<int,4> insetViewport(int width,int height,const std::array<int,4>& insets) {
    const auto left=std::min(insets[0],std::max(0,width-1));
    const auto top=std::min(insets[1],std::max(0,height-1));
    return {left,top,std::max(1,width-left-insets[2]),std::max(1,height-top-insets[3])};
}

void applyCanvasSettings(UiDocument& document,const Json& settings) {
    document.order=settings.value("order",document.order);
    document.focus=settings.value("focus",document.focus);
    const auto input=settings.value("input",std::string{});
    if (input=="modal" || input=="overlay") document.modal=input=="modal";
    if (const auto priority=settings.find("priority");priority!=settings.end()) {
        if (!priority->is_number_integer() || *priority < -10000 || *priority > 10000)
            throw std::runtime_error("Canvas priority must be an integer from -10000 to 10000");
        document.order=priority->get<int>();
        document.hasPriority=true;
    }
    if (!settings.contains("safeArea") && !settings.contains("anchor") && !settings.contains("size")) return;
    HudFrame frame;
    if (settings.contains("safeArea")) frame.safeArea=hudInsets(settings.at("safeArea"));
    if (const auto size=settings.find("size");size!=settings.end()) {
        if (!size->is_array() || size->size()!=2 || std::ranges::any_of(*size,[](const Json& axis) {
            return !axis.is_number_integer() || axis<1 || axis>4096;
        })) throw std::runtime_error("Canvas size requires [width, height] from 1 to 4096 px");
        frame.size=size->get<std::array<int,2>>();
    }
    const auto anchor=settings.value("anchor",std::string("top-left"));
    static constexpr std::array anchors{"top-left","top","top-right","left","center","right",
        "bottom-left","bottom","bottom-right"};
    const auto found=std::ranges::find(anchors,anchor);
    if (found==anchors.end()) throw std::runtime_error("Unknown Canvas anchor: "+anchor);
    const auto index=int(found-anchors.begin());
    frame.horizontal=index%3;
    frame.vertical=index/3;
    document.frame=frame;
}

UiDocument defaultNovelView(const std::filesystem::path& path) {
    return uiDocument(path,
#include "NovelView.inc"
    );
}

UiDocument textNovelView(const std::filesystem::path& file,const std::string* draft) {
    if (file.extension()!=".ui") throw std::runtime_error("Visual Novel View requires a version 2 .ui asset: "+file.string());
    auto view=draft?uiDocument(file,*draft):uiDocument(file);
    if (view.version!=2) throw std::runtime_error("Visual Novel View requires a version 2 .ui asset: "+file.string());
    return view;
}

UiDocument uiDocument(const fs::path& file,std::optional<UiRole> role) {
    return uiDocument(file,readText(file),role);
}

UiDocument uiDocument(const fs::path& file,std::string source,std::optional<UiRole> role) {
    const auto doc=readMarkup(source,file);
    return readUi(doc,file,std::move(source),role);
}

namespace {

void appendStyle(xmlNode* node,const std::string& style) {
    if (style.empty()) return;
    auto combined=attr(node,"style");
    if (!combined.empty()) combined+="; ";
    combined+=style;
    xmlSetProp(node,BAD_CAST "style",BAD_CAST combined.c_str());
}

std::string cssString(const std::string& value) {
    // RCSS consumes double quoted arguments without CSS escapes.
    if (value.find_first_of("\"\r\n")!=std::string::npos) return {};
    return '"'+value+'"';
}

std::string componentChoice(xmlNode* node,const char* key,
                            std::initializer_list<std::string_view> options,const char* fallback) {
    const auto value=attr(node,key);
    return std::ranges::find(options,value)!=options.end()?value:fallback;
}

std::string pixelRect(xmlNode* node,const char* key) {
    std::istringstream input(attr(node,key));
    std::string result;
    for (int i=0;i<4;++i) {
        int value=0;
        if (!(input>>value) || value<0) return "0 0 0 0";
        if (!result.empty()) result+=' ';
        result+=std::to_string(value);
    }
    return result;
}

void applyLayout(xmlNode* node) {
    if (!attr(node,"data-cn-columns").empty())
        appendStyle(node,"display: flex; flex-direction: row; flex-wrap: wrap; justify-content: flex-start;");
    if (attr(node,"data-cn-scroll")=="true" && !xmlHasProp(node,BAD_CAST "data-input"))
        xmlSetProp(node,BAD_CAST "data-input",BAD_CAST "capture");
}

void applyBlur(xmlNode* node) {
    const auto value=attr(node,"data-cn-blur-radius");
    if (value.empty() || value.front()=='+') return;
    std::istringstream input(value);
    input.imbue(std::locale::classic());
    float radius=0.f;
    if (!(input>>std::noskipws>>radius) || input.peek()!=std::char_traits<char>::eof() ||
        !std::isfinite(radius) || radius<=0.f) return;
    const auto property=attr(node,"data-cn-blur-mode")=="content"?"filter":"backdrop-filter";
    appendStyle(node,std::string(property)+": blur("+std::to_string(std::clamp(radius,0.f,48.f))+"dp);");
}

void applyAppearance(xmlNode* node) {
    applyLayout(node);
    applyBlur(node);
    if (xmlHasProp(node,BAD_CAST "data-attr-id")) {
        const auto id=attr(node,"id");
        if (!id.empty()) xmlSetProp(node,BAD_CAST "data-cn-design-id",BAD_CAST id.c_str());
    }
    const auto asset=attr(node,"data-cn-image");
    if (!asset.empty()) {
        const auto source=cssString(asset.starts_with("Assets/")?"/"+asset:asset);
        const auto tint=attr(node,"data-cn-tint");
        const auto mode=xmlHasProp(node,BAD_CAST "data-cn-slices")?"nine-slice":
            componentChoice(node,"data-cn-image-mode",{"stretch","fit","fill","tile"},"stretch");
        const auto sampling=componentChoice(node,"data-cn-sampling",{"linear","nearest"},"linear");
        if (!source.empty())
            appendStyle(node,"decorator: cn-image("+source+", "+mode+", "+sampling+", "+
                cssString(pixelRect(node,"data-cn-region"))+", "+cssString(pixelRect(node,"data-cn-slices"))+") border-box;");
        if (!tint.empty()) appendStyle(node,"image-color: "+tint+";");
    }
    const auto vertical=attr(node,"data-cn-text-vertical");
    if (vertical=="start" || vertical=="center" || vertical=="end") {
        auto* text=xmlNewNode(nullptr,BAD_CAST "span");
        xmlSetProp(text,BAD_CAST "data-cn-text-content",BAD_CAST "true");
        appendStyle(text,"display: block; width: 100%; min-width: 0;");
        // Text overflow applies to the actual inline formatting container.
        const auto overflow=attr(node,"data-cn-text-overflow");
        if (overflow=="ellipsis") appendStyle(text,"text-overflow: ellipsis; overflow-x: hidden; white-space: nowrap;");
        while (auto* content=node->children) {
            xmlUnlinkNode(content);
            xmlAddChild(text,content);
        }
        xmlAddChild(node,text);
        const auto justify=vertical=="center"?"center":vertical=="end"?"flex-end":"flex-start";
        appendStyle(node,std::string("display: flex; flex-direction: column; justify-content: ")+justify+";");
    } else if (attr(node,"data-cn-text-overflow")=="ellipsis") {
        appendStyle(node,"text-overflow: ellipsis; overflow-x: hidden; white-space: nowrap;");
    }
}

std::string trim(std::string_view text) {
    const auto first=text.find_first_not_of(" \t\n\r");
    if (first==std::string_view::npos) return {};
    return std::string(text.substr(first,text.find_last_not_of(" \t\n\r")-first+1));
}

using Declarations=std::vector<std::pair<std::string,std::string>>;
Declarations cssDeclarations(std::string_view text) {
    Declarations entries;
    std::size_t first=0;
    int depth=0;
    char quote=0;
    bool escaped=false;
    const auto append=[&](std::string_view part){
        const auto colon=part.find(':');
        if (colon==std::string_view::npos) return;
        auto name=trim(part.substr(0,colon)), value=trim(part.substr(colon+1));
        if (!name.empty() && !value.empty()) entries.emplace_back(std::move(name),std::move(value));
    };
    for (std::size_t i=0;i<text.size();++i) {
        const auto c=text[i];
        if (escaped) { escaped=false; continue; }
        if (c=='\\') { escaped=true; continue; }
        if (quote) {
            if (c==quote) quote=0;
        } else if (c=='"' || c=='\'') quote=c;
        else if (c=='(') ++depth;
        else if (c==')' && depth) --depth;
        else if (c==';' && !depth) {
            append(text.substr(first,i-first));
            first=i+1;
        }
    }
    append(text.substr(first));
    return entries;
}

void applyStates(xmlNode* node,std::string& stylesheet,const std::string& prefix,int& index) {
    constexpr std::array keys{"normal","hover","focus","active","selected","disabled"};
    constexpr std::array properties{"background-color","color","image-color","opacity","transform","border-color"};
    std::array<Declarations,keys.size()> states;
    std::vector<std::string> managed;
    for (std::size_t i=0;i<keys.size();++i) {
        const auto key=std::string("data-cn-state-")+keys[i];
        for (auto& [name,value] : cssDeclarations(attr(node,key.c_str()))) {
            if (std::ranges::find(properties,name)==properties.end()) continue;
            if (value.find_first_of("{}")!=std::string::npos) continue;
            if (std::ranges::find(managed,name)==managed.end()) managed.push_back(name);
            states[i].emplace_back(std::move(name),std::move(value));
        }
    }
    const auto visible=attr(node,"data-cn-visible-if");
    if (!visible.empty() && std::ranges::find(managed,"opacity")==managed.end()) managed.push_back("opacity");
    if (!managed.empty()) {
        const auto id=prefix+std::to_string(++index);
        const auto selector="[data-cn-style-key=\""+id+"\"]";
        xmlSetProp(node,BAD_CAST "data-cn-style-key",BAD_CAST id.c_str());
        std::string keep,base;
        for (const auto& [name,value] : cssDeclarations(attr(node,"style"))) {
            auto& target=std::ranges::find(managed,name)==managed.end()?keep:base;
            target+=name+": "+value+"; ";
        }
        xmlSetProp(node,BAD_CAST "style",BAD_CAST keep.c_str());
        const auto block=[&](const std::string& selectors,const std::string& declarations) {
            if (!declarations.empty()) stylesheet+=selectors+" { "+declarations+" }\n";
        };
        base+=([&]{
            std::string css;
            for (const auto& [name,value] : states[0]) css+=name+": "+value+"; ";
            return css;
        })();
        // Keep authored local base properties above general class styles but below the state rules.
        block(selector+selector,base);
        for (std::size_t i=1;i<keys.size();++i) {
            std::string css;
            for (const auto& [name,value] : states[i]) css+=name+": "+value+"; ";
            const auto key=std::string(keys[i]);
            auto when=selector+selector+"[data-cn-preview-state=\""+key+"\"]";
            if (key=="selected") when+=", "+selector+selector+".selected, "+selector+selector+"[aria-selected=\"true\"]";
            else if (key=="disabled") when+=", "+selector+selector+"[disabled], "+selector+selector+":disabled";
            else when+=", "+selector+selector+":"+key;
            block(when,css);
        }
        if (!visible.empty()) {
            const auto expression="!("+visible+")";
            xmlSetProp(node,BAD_CAST "data-class-cn-transition-hidden",BAD_CAST expression.c_str());
            block(selector+selector+selector+".cn-transition-hidden","opacity: 0; pointer-events: none; focus: none;");
            for (auto* parent=node;parent && parent->type==XML_ELEMENT_NODE;parent=parent->parent) {
                if (!xmlStrEqual(parent->name,BAD_CAST "body")) continue;
                if (!xmlHasProp(parent,BAD_CAST "data-model")) xmlSetProp(parent,BAD_CAST "data-model",BAD_CAST "ui");
                break;
            }
        }
    }
    const auto milliseconds=attr(node,"data-cn-transition-ms");
    if (!milliseconds.empty()) {
        int duration=0;
        const auto end=milliseconds.data()+milliseconds.size();
        const auto converted=std::from_chars(milliseconds.data(),end,duration);
        if (converted.ec==std::errc{} && converted.ptr==end && duration>0) {
            const auto durationText=std::to_string(float(std::clamp(duration,1,10000))/1000.f)+"s ";
            const auto easing=componentChoice(node,"data-cn-transition-easing",{"linear","quadratic-out","quadratic-in-out",
                "cubic-out","cubic-in-out"},"quadratic-out");
            std::string declaration="transition: ";
            for (const auto* property : properties) declaration+=std::string(property)+" "+durationText+easing+", ";
            declaration.replace(declaration.size()-2,2,";");
            appendStyle(node,declaration);
        }
    }
}


}

std::string renderableUiMarkup(const UiDocument& document) {
    if (document.source.find("data-cn-")==std::string::npos && document.source.find("data-attr-id")==std::string::npos) return document.source;
    const auto xml=readMarkup(document.source,document.path);
    std::string stylesheet;
    int stateIndex=0;
    const auto statePrefix=std::to_string(fs::hash_value(document.path))+"-";
    const auto clipStyles=R"(
        [data-cn-scroll] scrollbarvertical { width: 8dp; margin-left: 2dp; }
        [data-cn-scroll] scrollbarhorizontal { height: 8dp; margin-top: 2dp; }
        [data-cn-scroll] slidertrack { background-color: #20232b; }
        [data-cn-scroll] sliderbar { background-color: #626b7e; min-height: 10dp; min-width: 10dp; }
        [data-cn-scroll] sliderbar:hover { background-color: #8995ac; }
    )";
    if (document.source.find("data-cn-scroll")!=std::string::npos) stylesheet+=clipStyles;
    if (document.source.find("data-cn-image")!=std::string::npos) stylesheet+="div[data-cn-image] { display: block; }\n";
    const auto prepare=[&](auto& self,xmlNode* item)->void {
        for (auto* child=item->children;child;) {
            auto* next=child->next;
            if (child->type==XML_ELEMENT_NODE) {
                if (attr(child,"data-cn-enabled")=="false") {
                    xmlUnlinkNode(child);
                    xmlFreeNode(child);
                } else {
                    self(self,child);
                    applyAppearance(child);
                    applyStates(child,stylesheet,statePrefix,stateIndex);
                }
            }
            child=next;
        }
    };
    auto* root=xmlDocGetRootElement(xml.get());
    for (auto* child=root->children;child;child=child->next)
        if (child->type==XML_ELEMENT_NODE && xmlStrEqual(child->name,BAD_CAST "body")) {
            if (attr(child,"data-cn-enabled")=="false") {
                xmlFreeNodeList(child->children);
                child->children=nullptr;
                child->last=nullptr;
                xmlSetProp(child,BAD_CAST "style",BAD_CAST "display: none;");
            } else {
                prepare(prepare,child);
                applyAppearance(child);
                applyStates(child,stylesheet,statePrefix,stateIndex);
            }
        }
    const bool nativeTemplate=xmlStrEqual(root->name,BAD_CAST "template");
    if (!stylesheet.empty() || nativeTemplate) {
        auto* head=root->children;
        while (head && (head->type!=XML_ELEMENT_NODE || !xmlStrEqual(head->name,BAD_CAST "head"))) head=head->next;
        if (!head) {
            head=xmlNewNode(nullptr,BAD_CAST "head");
            if (root->children) xmlAddPrevSibling(root->children,head);
            else xmlAddChild(root,head);
        }
        if (!stylesheet.empty()) {
            auto* style=xmlNewChild(head,nullptr,BAD_CAST "style",nullptr);
            xmlAddChild(style,xmlNewText(BAD_CAST stylesheet.c_str()));
        } else if (!head->children) {
            // The native RmlUi template loader requires an explicit closing head tag.
            xmlAddChild(head,xmlNewText(BAD_CAST "\n"));
        }
    }
    xmlChar* markup=nullptr;
    int length=0;
    xmlDocDumpMemoryEnc(xml.get(),&markup,&length,"UTF-8");
    if (!markup) throw std::runtime_error("Could not prepare UI markup");
    std::string result(reinterpret_cast<const char*>(markup),length);
    xmlFree(markup);
    return result;
}

std::vector<InterfaceElement> interfaceElements(const fs::path& file,std::optional<UiRole> expectedRole) {
    const auto doc=read(file);
    if (file.extension()==".ui" && readUi(doc,file,{},expectedRole).version==2) return {};
    return readElements(doc);
}

std::vector<InterfaceElement> interfaceElements(std::string_view source,const fs::path& file) {
    const auto doc=readMarkup(source,file);
    if (file.extension()==".ui" && readUi(doc,file,{},{}).version==2) return {};
    return readElements(doc);
}

void setInterfaceElement(const fs::path& file,std::size_t index,const InterfaceElement& element) {
    const auto doc=read(file);
    xmlNode* match=nullptr;
    std::size_t current=0;
    forElements(xmlDocGetRootElement(doc.get()),[&](xmlNode* node,std::string_view tag){
        if (current++==index && tag==element.tag && attr(node,"id")==element.id) match=node;
    });
    if (!match) throw std::runtime_error("The UI element changed on disk");
    const auto parentOffset=readElements(doc).at(index).parentOffset;
    constexpr std::array keys{"x","y","width","height"};
    for (std::size_t offset=0;offset<keys.size();++offset) {
        const auto coordinate=element.bounds[offset];
        if (!std::isfinite(coordinate) || std::abs(coordinate)>100000 || (offset>=2 && coordinate<=0))
            throw std::runtime_error("Invalid element coordinates or size");
        const auto authored=offset<2?coordinate-parentOffset[offset]:coordinate;
        xmlSetProp(match,BAD_CAST keys[offset],BAD_CAST std::to_string(authored).c_str());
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
