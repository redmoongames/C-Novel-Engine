#include "UI/ResponsiveUi.hpp"
#include "UI/NovelTextLayout.hpp"
#include "Core/FrameProfile.hpp"
#include "UI/ImageDecorator.hpp"
#include "UI/SdlUiLayers.hpp"

#include "stb_image.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/StyleSheetContainer.h>
#include "FontEngineInterfaceHarfBuzz.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace cn {
namespace {

std::string utf8(const fs::path& path) {
    const auto value=path.generic_u8string();
    return {value.begin(),value.end()};
}

class ProjectFiles final : public Rml::FileInterface {
public:
    const fs::path* root=nullptr;
    const UiSources* overrides=nullptr;

    Rml::FileHandle Open(const Rml::String& source) override {
        if (!root || source.find("://")!=std::string::npos) return {};
        try {
            const auto path=fs::weakly_canonical(*root/fs::path(std::u8string(source.begin(),source.end())));
            if (!containsPath(*root,path)) return {};
            const std::string* draft=nullptr;
            if (overrides) {
                const auto match=overrides->find(path);
                if (match!=overrides->end()) draft=&match->second;
            }
            if (path.extension()==".rml" && (draft || fs::is_regular_file(path))) {
                const auto text=draft?*draft:readText(path);
                if (text.find("<template")!=std::string::npos && text.find("data-cn-")!=std::string::npos) {
                    const UiDocument document{path,text,UiRole::Rpg,2,0,{},false};
                    const auto markup=renderableUiMarkup(document);
                    std::unique_ptr<SDL_IOStream,decltype(&SDL_CloseIO)> file(SDL_IOFromDynamicMem(),SDL_CloseIO);
                    if (!file || SDL_WriteIO(file.get(),markup.data(),markup.size())!=markup.size() ||
                        SDL_SeekIO(file.get(),0,SDL_IO_SEEK_SET)<0) return {};
                    return reinterpret_cast<Rml::FileHandle>(file.release());
                }
            }
            if (draft) return reinterpret_cast<Rml::FileHandle>(SDL_IOFromConstMem(draft->data(),draft->size()));
            return reinterpret_cast<Rml::FileHandle>(SDL_IOFromFile(utf8(path).c_str(),"rb"));
        } catch (const std::exception&) { return {}; }
    }

    void Close(Rml::FileHandle file) override { SDL_CloseIO(reinterpret_cast<SDL_IOStream*>(file)); }
    size_t Read(void* out,size_t size,Rml::FileHandle file) override {
        return SDL_ReadIO(reinterpret_cast<SDL_IOStream*>(file),out,size);
    }
    bool Seek(Rml::FileHandle file,long offset,int origin) override {
        const auto whence=origin==SEEK_SET?SDL_IO_SEEK_SET:origin==SEEK_CUR?SDL_IO_SEEK_CUR:SDL_IO_SEEK_END;
        return SDL_SeekIO(reinterpret_cast<SDL_IOStream*>(file),offset,whence)>=0;
    }
    size_t Tell(Rml::FileHandle file) override {
        return static_cast<size_t>(std::max<Sint64>(0,SDL_TellIO(reinterpret_cast<SDL_IOStream*>(file))));
    }
};

class UiLog final : public Rml::SystemInterface {
public:
    std::vector<std::string>* messages=nullptr;
    bool LogMessage(Rml::Log::Type type,const Rml::String& message) override {
        if (messages && (type==Rml::Log::LT_ERROR || type==Rml::Log::LT_WARNING)) {
            messages->push_back(message);
            return true;
        }
        return Rml::SystemInterface::LogMessage(type,message);
    }
};

class ProjectFontEngine final : public FontEngineInterfaceHarfBuzz {
public:
    explicit ProjectFontEngine(ProjectFiles& files):files_(files) {}

    int GetStringWidth(Rml::FontFaceHandle handle,Rml::StringView text,const Rml::TextShapingContext& context,
                       Rml::Character prior) override {
        return FontEngineInterfaceHarfBuzz::GetStringWidth(handle,text,shapingContext(text,context),prior);
    }

    int GenerateString(Rml::RenderManager& renderer,Rml::FontFaceHandle handle,Rml::FontEffectsHandle effects,
                       Rml::StringView text,Rml::Vector2f position,Rml::ColourbPremultiplied color,float opacity,
                       const Rml::TextShapingContext& context,Rml::TexturedMeshList& meshes) override {
        return FontEngineInterfaceHarfBuzz::GenerateString(renderer,handle,effects,text,position,color,opacity,
                                                        shapingContext(text,context),meshes);
    }

    bool LoadFontFace(const Rml::String& source,int index,const Rml::String& family,Rml::Style::FontStyle style,
                      Rml::Style::FontWeight weight,bool fallback) override {
        if (!files_.root) return false;
        const auto key=std::pair{*files_.root,source};
        const auto face=std::tuple{key,index,family,style,weight,fallback};
        if (loaded_.contains(face)) return true;
        auto found=bytes_.find(key);
        if (found==bytes_.end()) {
            Rml::String data;
            if (!files_.LoadFile(source,data)) {
                Rml::Log::Message(Rml::Log::LT_WARNING,"Could not load UI font: %s",source.c_str());
                return false;
            }
            found=bytes_.emplace(key,std::move(data)).first;
        }
        const auto& data=found->second;
        if (!FontEngineInterfaceHarfBuzz::LoadFontFace(
                {reinterpret_cast<const Rml::byte*>(data.data()),data.size()},index,family,style,weight,fallback))
            return false;
        loaded_.insert(face);
        return true;
    }

private:
    static Rml::TextShapingContext shapingContext(Rml::StringView text,const Rml::TextShapingContext& context) {
        // A missing translation can leave an English label under an RTL document language.
        if (context.text_direction==Rml::Style::Direction::Auto && novelUsesRightToLeftLayout(context.language) &&
            std::ranges::all_of(text,[](unsigned char value) { return value<0x80; }))
            return {englishLanguage_,Rml::Style::Direction::Ltr,context.font_kerning,context.letter_spacing};
        return context;
    }
    inline static const Rml::String englishLanguage_="en";

    using FontFile=std::pair<fs::path,Rml::String>;
    using FontFace=std::tuple<FontFile,int,Rml::String,Rml::Style::FontStyle,Rml::Style::FontWeight,bool>;
    ProjectFiles& files_;
    std::map<FontFile,Rml::String> bytes_;
    std::set<FontFace> loaded_;
};

class ScreenCameraElement final : public Rml::Element {
public:
    using Rml::Element::Element;
    SDL_Renderer* renderer=nullptr;
    SDL_Texture* texture=nullptr;

protected:
    void OnRender() override {
        if (!texture) return;
        const auto origin=GetAbsoluteOffset();
        const auto size=GetBox().GetSize();
        float width=0.f,height=0.f;
        if (!SDL_GetTextureSize(texture,&width,&height) || width<=0 || height<=0) return;
        const SDL_FRect bounds{origin.x,origin.y,size.x,size.y};
        SDL_SetRenderDrawColor(renderer,0,0,0,255);
        SDL_RenderFillRect(renderer,&bounds);
        const auto scale=std::min(size.x/width,size.y/height);
        const SDL_FRect image{origin.x+(size.x-width*scale)/2.f,origin.y+(size.y-height*scale)/2.f,width*scale,height*scale};
        SDL_RenderTexture(renderer,texture,nullptr,&image);
    }
};

struct RmlSession {
    ProjectFiles files;
    UiLog system;
    ProjectFontEngine fontEngine{files};
    std::unique_ptr<ImageDecoratorInstancer> images;
    Rml::ElementInstancerGeneric<ScreenCameraElement> screenCamera;
    std::map<fs::path,std::string> fontBytes;
    bool fontsLoaded=false;
    unsigned nextContext=0;

    RmlSession() {
        Rml::SetFileInterface(&files);
        Rml::SetSystemInterface(&system);
        Rml::SetFontEngineInterface(&fontEngine);
        for (const auto* language : {"ar","fa","ur","ps"})
            fontEngine.RegisterLanguage(language,"Arab",TextFlowDirection::RightToLeft);
        for (const auto* language : {"he","yi"})
            fontEngine.RegisterLanguage(language,"Hebr",TextFlowDirection::RightToLeft);
        for (const auto* language : {"hi","mr","ne","sa"})
            fontEngine.RegisterLanguage(language,"Deva",TextFlowDirection::LeftToRight);
        if (!Rml::Initialise()) throw std::runtime_error("Could not initialise RmlUi");
        images=std::make_unique<ImageDecoratorInstancer>();
        Rml::Factory::RegisterDecoratorInstancer("cn-image",images.get());
        Rml::Factory::RegisterElementInstancer("cn-camera-pass",&screenCamera);
    }
    ~RmlSession() { Rml::Shutdown(); }

    void loadFonts(const fs::path& assets) {
        if (fontsLoaded) return;
        auto directory=assets;
        if (!fs::is_regular_file(directory/"fonts.json")) directory=bundledUiFonts();
        if (directory.empty()) throw std::runtime_error("Built-in UI font pack is missing");
        const auto pack=readJson(directory/"fonts.json");
        const auto face=[&](const std::string& filename,const std::string& family,Rml::Style::FontStyle style,
                            Rml::Style::FontWeight weight,bool fallback) {
            const auto file=directory/filename;
            auto entry=fontBytes.find(file);
            if (entry==fontBytes.end()) entry=fontBytes.emplace(file,readText(file)).first;
            const auto& data=entry->second;
            const auto* bytes=reinterpret_cast<const Rml::byte*>(data.data());
            if (!Rml::LoadFontFace({bytes,data.size()},family,style,weight,fallback)) {
                throw std::runtime_error("Could not load UI font: "+utf8(file));
            }
        };
        face(pack.at("regular"),"cnovel",Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Auto,false);
        face(pack.at("italic"),"cnovel",Rml::Style::FontStyle::Italic,Rml::Style::FontWeight::Auto,false);
        face(pack.at("regular"),"cnovel-fallback",Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Normal,true);
        for (const auto& entry : pack.at("fallbacks")) {
            const auto name=entry.get<std::string>();
            face(name,fs::path(name).stem().string(),Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Normal,true);
        }
        fontsLoaded=true;
    }
};

RmlSession& session() {
    static RmlSession value;
    return value;
}

struct FileScope {
    RmlSession& rml=session();
    ProjectFiles& files=rml.files;
    const fs::path* root;
    const UiSources* overrides;
    std::vector<std::string>* messages;
    FileScope(const fs::path& path,const UiSources& sources,std::vector<std::string>& diagnostics)
        :root(std::exchange(files.root,&path)),overrides(std::exchange(files.overrides,&sources)),
         messages(std::exchange(rml.system.messages,&diagnostics)) {}
    ~FileScope() { files.root=root; files.overrides=overrides; rml.system.messages=messages; }
};

class SdlUiRenderer final : public Rml::RenderInterface {
public:
    explicit SdlUiRenderer(SDL_Renderer* renderer):renderer_(renderer),layers_(renderer) {}
    void begin() { layers_.begin(); }

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,Rml::Span<const int> indices) override {
        auto mesh=std::make_unique<Mesh>();
        mesh->vertices.reserve(vertices.size());
        for (const auto& vertex : vertices) {
            const auto& c=vertex.colour;
            const auto alpha=static_cast<float>(c.alpha);
            const auto channel=[&](unsigned value) { return alpha>0.f?std::min(1.f,value/alpha):0.f; };
            mesh->vertices.push_back({{vertex.position.x,vertex.position.y},
                {channel(c.red),channel(c.green),channel(c.blue),alpha/255.f},{vertex.tex_coord.x,vertex.tex_coord.y}});
        }
        mesh->indices.assign(indices.begin(),indices.end());
        return reinterpret_cast<Rml::CompiledGeometryHandle>(mesh.release());
    }

    void RenderGeometry(Rml::CompiledGeometryHandle handle,Rml::Vector2f offset,Rml::TextureHandle texture) override {
        if (!layers_.canDraw()) return;
        const auto& mesh=positionMesh(handle,offset);
        auto* image=reinterpret_cast<SDL_Texture*>(texture);
        // The SDL software triangle path can drop large textured quads.
        if (image && vertices_.size()==4 && mesh.indices.size()==6 &&
            std::ranges::equal(mesh.indices,std::array{0,3,1,1,3,2})) {
            const auto& topLeft=vertices_[0];
            const auto& topRight=vertices_[1];
            const auto& bottomRight=vertices_[2];
            const auto& bottomLeft=vertices_[3];
            const auto opaque=[](const SDL_Vertex& vertex) {
                return vertex.color.r==1.f && vertex.color.g==1.f && vertex.color.b==1.f && vertex.color.a==1.f;
            };
            const SDL_FRect bounds{topLeft.position.x,topLeft.position.y,
                bottomRight.position.x-topLeft.position.x,bottomRight.position.y-topLeft.position.y};
            if (bounds.w>0 && bounds.h>0 && topLeft.position.x==bottomLeft.position.x &&
                topLeft.position.y==topRight.position.y && bottomRight.position.x==topRight.position.x &&
                bottomRight.position.y==bottomLeft.position.y && topLeft.tex_coord.x==0.f && topLeft.tex_coord.y==0.f &&
                topRight.tex_coord.x==1.f && topRight.tex_coord.y==0.f && bottomLeft.tex_coord.x==0.f &&
                bottomLeft.tex_coord.y==1.f && bottomRight.tex_coord.x==1.f && bottomRight.tex_coord.y==1.f &&
                std::ranges::all_of(vertices_,opaque) && SDL_RenderTexture(renderer_,image,nullptr,&bounds)) return;
        }
        const auto ok=SDL_RenderGeometry(renderer_,image,vertices_.data(),
                           static_cast<int>(vertices_.size()),mesh.indices.data(),static_cast<int>(mesh.indices.size()));
        if (!ok) Rml::Log::Message(Rml::Log::LT_ERROR,"Cannot draw UI geometry: %s",SDL_GetError());
    }

    void EnableClipMask(bool enabled) override { layers_.maskEnabled(enabled); }
    void RenderToClipMask(Rml::ClipMaskOperation operation,Rml::CompiledGeometryHandle handle,Rml::Vector2f offset) override {
        const auto& mesh=positionMesh(handle,offset);
        layers_.mask(operation,vertices_,mesh.indices);
    }
    Rml::LayerHandle PushLayer() override { return layers_.push(); }
    void PopLayer() override { layers_.pop(); }
    void CompositeLayers(Rml::LayerHandle source,Rml::LayerHandle destination,Rml::BlendMode blend,
                         Rml::Span<const Rml::CompiledFilterHandle> filters) override {
        layers_.composite(source,destination,blend,filters);
    }
    Rml::CompiledFilterHandle CompileFilter(const Rml::String& name,const Rml::Dictionary& parameters) override {
        if (name!="blur") return 0;
        return reinterpret_cast<Rml::CompiledFilterHandle>(new float(std::clamp(Rml::Get(parameters,"sigma",0.f),0.f,64.f)));
    }
    void ReleaseFilter(Rml::CompiledFilterHandle filter) override { delete reinterpret_cast<float*>(filter); }

    void ReleaseGeometry(Rml::CompiledGeometryHandle handle) override { delete reinterpret_cast<Mesh*>(handle); }
    void EnableScissorRegion(bool enable) override {
        clipped_=enable;
        layers_.scissor(enable?&clip_:nullptr);
    }
    void SetScissorRegion(Rml::Rectanglei region) override {
        clip_={region.Left(),region.Top(),region.Width(),region.Height()};
        if (clipped_) layers_.scissor(&clip_);
    }
    void SetTransform(const Rml::Matrix4f* transform) override {
        transform_=transform?std::optional<Rml::Matrix4f>{*transform}:std::nullopt;
    }
    Rml::TextureHandle LoadTexture(Rml::Vector2i& size,const Rml::String& source) override {
        Rml::String bytes;
        const bool nearest=source.ends_with(nearestImageSuffix);
        const auto file=nearest?source.substr(0,source.size()-nearestImageSuffix.size()):source;
        if (!session().files.LoadFile(file,bytes) || bytes.size()>std::numeric_limits<int>::max()) {
            Rml::Log::Message(Rml::Log::LT_ERROR,"Cannot read UI texture: %s",file.c_str());
            return {};
        }
        int width=0,height=0,channels=0;
        const std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> image(
            stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),static_cast<int>(bytes.size()),
                                  &width,&height,&channels,4),stbi_image_free);
        if (!image) {
            Rml::Log::Message(Rml::Log::LT_ERROR,"Cannot decode UI texture %s: %s",file.c_str(),stbi_failure_reason());
            return {};
        }
        size={width,height};
        const auto handle=texture(image.get(),size);
        if (!handle)
            Rml::Log::Message(Rml::Log::LT_ERROR,"Cannot create UI texture %s (%d x %d): %s",file.c_str(),width,height,SDL_GetError());
        if (nearest && handle) SDL_SetTextureScaleMode(reinterpret_cast<SDL_Texture*>(handle),SDL_SCALEMODE_NEAREST);
        return handle;
    }
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source,Rml::Vector2i size) override {
        std::vector<Rml::byte> data(source.begin(),source.end());
        for (std::size_t i=0;i+3<data.size();i+=4) {
            const auto alpha=data[i+3];
            if (alpha)
                for (std::size_t channel=0;channel<3;++channel)
                    data[i+channel]=static_cast<Rml::byte>(std::min(255,(data[i+channel]*255+alpha/2)/alpha));
        }
        return texture(data.data(),size);
    }
    void ReleaseTexture(Rml::TextureHandle handle) override { SDL_DestroyTexture(reinterpret_cast<SDL_Texture*>(handle)); }

private:
    struct Mesh { std::vector<SDL_Vertex> vertices; std::vector<int> indices; };

    const Mesh& positionMesh(Rml::CompiledGeometryHandle handle,Rml::Vector2f offset) {
        const auto& mesh=*reinterpret_cast<const Mesh*>(handle);
        vertices_=mesh.vertices;
        for (auto& vertex : vertices_) {
            vertex.position.x+=offset.x;
            vertex.position.y+=offset.y;
            if (transform_) {
                const auto point=*transform_*Rml::Vector4f(vertex.position.x,vertex.position.y,0.f,1.f);
                if (point.w!=0.f) vertex.position={point.x/point.w,point.y/point.w};
            }
        }
        return mesh;
    }

    Rml::TextureHandle texture(const unsigned char* pixels,Rml::Vector2i size) const {
        const std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
            SDL_CreateSurfaceFrom(size.x,size.y,SDL_PIXELFORMAT_RGBA32,const_cast<unsigned char*>(pixels),size.x*4),
            SDL_DestroySurface);
        if (!surface) return {};
        auto* output=SDL_CreateTextureFromSurface(renderer_,surface.get());
        if (output) SDL_SetTextureBlendMode(output,SDL_BLENDMODE_BLEND);
        return reinterpret_cast<Rml::TextureHandle>(output);
    }

    SDL_Renderer* renderer_;
    SdlUiLayers layers_;
    std::vector<SDL_Vertex> vertices_;
    std::optional<Rml::Matrix4f> transform_;
    SDL_Rect clip_{};
    bool clipped_=false;
};

int modifiers(SDL_Keymod source) {
    int result=0;
    if (source & SDL_KMOD_SHIFT) result|=Rml::Input::KM_SHIFT;
    if (source & SDL_KMOD_CTRL) result|=Rml::Input::KM_CTRL;
    if (source & SDL_KMOD_ALT) result|=Rml::Input::KM_ALT;
    if (source & SDL_KMOD_GUI) result|=Rml::Input::KM_META;
    return result;
}

Rml::Input::KeyIdentifier keyId(SDL_Scancode code) {
    using namespace Rml::Input;
    if (code>=SDL_SCANCODE_A && code<=SDL_SCANCODE_Z) return KeyIdentifier(int(KI_A)+int(code)-int(SDL_SCANCODE_A));
    if (code>=SDL_SCANCODE_1 && code<=SDL_SCANCODE_9) return KeyIdentifier(int(KI_1)+int(code)-int(SDL_SCANCODE_1));
    switch (code) {
        case SDL_SCANCODE_0: return KI_0;
        case SDL_SCANCODE_TAB: return KI_TAB;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return KI_RETURN;
        case SDL_SCANCODE_SPACE: return KI_SPACE;
        case SDL_SCANCODE_ESCAPE: return KI_ESCAPE;
        case SDL_SCANCODE_LEFT: return KI_LEFT;
        case SDL_SCANCODE_RIGHT: return KI_RIGHT;
        case SDL_SCANCODE_UP: return KI_UP;
        case SDL_SCANCODE_DOWN: return KI_DOWN;
        case SDL_SCANCODE_BACKSPACE: return KI_BACK;
        case SDL_SCANCODE_DELETE: return KI_DELETE;
        case SDL_SCANCODE_HOME: return KI_HOME;
        case SDL_SCANCODE_END: return KI_END;
        default: return KI_UNKNOWN;
    }
}

template<class Visit>
void visitElements(Rml::Element* element,const Visit& visit) {
    visit(element);
    for (int i=0;i<element->GetNumChildren();++i) visitElements(element->GetChild(i),visit);
}

bool layoutGrid(Rml::Element* element) {
    const auto columns=element->GetAttribute<int>("data-cn-columns",0);
    if (columns<1 || !element->IsVisible(true)) return false;
    const auto& box=element->GetBox();
    const float width=std::max(0.f,element->GetClientWidth()-
        box.GetEdge(Rml::BoxArea::Padding,Rml::BoxEdge::Left)-box.GetEdge(Rml::BoxArea::Padding,Rml::BoxEdge::Right));
    const auto gap=element->GetComputedValues().column_gap();
    using Length=Rml::Style::LengthPercentage;
    // RmlUi resolves flex column-gap percentages against the container's width.
    const auto spacing=gap.type==Length::Percentage?width*gap.value/100.f:gap.value;
    const auto basis=std::floor(std::max(0.f,width-spacing*float(columns-1))/float(columns));
    bool changed=false;
    for (int i=0;i<element->GetNumChildren();++i) {
        auto* child=element->GetChild(i);
        if (child->GetTagName()=="#text") continue;
        const auto* local=child->GetLocalProperty(Rml::PropertyId::FlexBasis);
        if (child->HasAttribute("data-cn-grid-cell") && local && local->unit==Rml::Unit::PX && local->Get<float>()==basis) continue;
        child->SetAttribute("data-cn-grid-cell","true");
        child->SetProperty("box-sizing","border-box");
        child->SetProperty("margin","0px");
        child->SetProperty("min-width","0px");
        child->SetProperty("flex-grow","0");
        child->SetProperty("flex-shrink","0");
        child->SetProperty(Rml::PropertyId::FlexBasis,Rml::Property(basis,Rml::Unit::PX));
        changed=true;
    }
    return changed;
}

const char* languageFace(std::string_view language) {
    language=language.substr(0,language.find('-'));
    if (language=="ar" || language=="fa" || language=="ur" || language=="ps") return "NotoSansArabic";
    if (language=="he" || language=="yi") return "NotoSansHebrew";
    if (language=="hi" || language=="mr" || language=="ne" || language=="sa") return "NotoSansDevanagari";
    if (language=="bn" || language=="as") return "NotoSansBengali";
    if (language=="pa") return "NotoSansGurmukhi";
    if (language=="gu") return "NotoSansGujarati";
    if (language=="or") return "NotoSansOriya";
    if (language=="ta") return "NotoSansTamil";
    if (language=="te") return "NotoSansTelugu";
    if (language=="kn") return "NotoSansKannada";
    if (language=="ml") return "NotoSansMalayalam";
    if (language=="si") return "NotoSansSinhala";
    if (language=="th") return "NotoSansThai";
    if (language=="lo") return "NotoSansLao";
    if (language=="km") return "NotoSansKhmer";
    if (language=="my") return "NotoSansMyanmar";
    return nullptr;
}

void useLanguageFaces(Rml::Element* element,const Rml::String& inherited) {
    const auto language=element->GetAttribute<Rml::String>("lang",inherited);
    if (const auto* family=languageFace(language)) {
        const auto current=element->GetProperty<Rml::String>("font-family");
        if (current=="cnovel" || current==(languageFace(inherited)?languageFace(inherited):"cnovel")) {
            if (current!=family) element->SetProperty("font-family",family);
        }
    }
    for (int i=0;i<element->GetNumChildren();++i)
        if (auto* child=element->GetChild(i); child->GetTagName()!="#text") useLanguageFaces(child,language);
}

bool inputControl(const Rml::Element* element) {
    if (!element) return false;
    const auto& tag=element->GetTagName();
    return tag=="button" || tag=="input" || tag=="select" || tag=="textarea" || element->HasAttribute("data-action");
}
}

bool disabledAction(const Rml::Element* element) {
    for (;element;element=element->GetParentNode())
        if (element->HasAttribute("disabled") || element->IsClassSet("cn-transition-hidden")) return true;
    return false;
}

namespace {
class VariableScope final : public Rml::VariableDefinition {
public:
    VariableScope():VariableDefinition(Rml::DataVariableType::Struct) {}

    Rml::DataVariable Child(void* pointer,const Rml::DataAddressEntry& address) override {
        auto& variables=*static_cast<Json*>(pointer);
        const auto value=variables.find(address.name);
        if (value==variables.end()) return {};
        return {&valueDefinition_,&*value};
    }

private:
    class Value final : public Rml::VariableDefinition {
    public:
        Value():VariableDefinition(Rml::DataVariableType::Scalar) {}
        bool Get(void* pointer,Rml::Variant& result) override {
            const auto& value=*static_cast<const Json*>(pointer);
            if (value.is_boolean()) result=value.get<bool>();
            else if (value.is_number_integer()) result=value.get<std::int64_t>();
            else if (value.is_string()) result=value.get_ref<const std::string&>();
            else return false;
            return true;
        }
    } valueDefinition_;
};
}

struct ResponsiveUi::Impl final : Rml::EventListener {
    fs::path root;
    UiSources sources;
    SDL_Renderer* renderer;
    SdlUiRenderer backend;
    std::string contextId;
    Rml::Context* context=nullptr;
    UiState state;
    VariableScope variableScope;
    Json gameVariables=Json::object(),sceneVariables=Json::object();
    Rml::DataModelHandle model;
    std::map<std::string,Rml::ElementDocument*> documents;
    std::map<std::string,HudFrame> frames;
    std::map<std::string,ScreenViewport> viewports;
    std::map<std::string,ScreenCameraElement*> cameras;

    void layoutFrame(const std::string& id,const HudFrame& frame,int width,int height) {
        int x=0,y=0;
        if (const auto view=viewports.find(id);view!=viewports.end()) {
            const auto [left,top,w,h]=view->second;
            x=std::lround(left*width);
            y=std::lround(top*height);
            width=std::max(1,int(std::lround((left+w)*width))-x);
            height=std::max(1,int(std::lround((top+h)*height))-y);
        }
        const auto available=insetViewport(width,height,frame.safeArea);
        const auto w=frame.size[0]?std::min(frame.size[0],available[2]):available[2];
        const auto h=frame.size[1]?std::min(frame.size[1],available[3]):available[3];
        const auto left=x+available[0]+(available[2]-w)*frame.horizontal/2;
        const auto top=y+available[1]+(available[3]-h)*frame.vertical/2;
        auto* document=documents.at(id);
        document->SetProperty("position","absolute");
        document->SetProperty("margin","0px");
        document->SetProperty("box-sizing","border-box");
        document->SetProperty("overflow","hidden");
        document->SetProperty("left",std::to_string(left)+"px");
        document->SetProperty("top",std::to_string(top)+"px");
        document->SetProperty("right","auto");
        document->SetProperty("bottom","auto");
        document->SetProperty("width",std::to_string(w)+"px");
        document->SetProperty("height",std::to_string(h)+"px");
    }
    std::vector<std::string> actions,diagnostics;
    std::map<std::string,std::string> documentMarkup;
    Json lastInput;
    std::string lastAction;
    std::string language,languageBadge;
    bool languageMenu=false;
    std::function<std::string(const std::string&)> translate;

    Impl(SDL_Renderer* output,const fs::path& project,const fs::path& font)
        :root(fs::weakly_canonical(project)),renderer(output),backend(output),
         contextId("cnovel-"+std::to_string(++session().nextContext)) {
        session().loadFonts(font);
        context=Rml::CreateContext(contextId,{1,1},&backend);
        if (!context) throw std::runtime_error("Could not create an RmlUi context");
        context->GetRootElement()->SetProperty("font-family","cnovel");
        auto data=context->CreateDataModel("ui");
        data.RegisterTransformFunc("loc",[this](const Rml::VariantList& args) -> Rml::Variant {
            if (args.empty()) return Rml::Variant(Rml::String{});
            const auto key=args.front().Get<Rml::String>();
            return Rml::Variant(translate?translate(key):key);
        });
        data.BindCustomDataVariable("game_vars",{&variableScope,&gameVariables});
        data.BindCustomDataVariable("scene_vars",{&variableScope,&sceneVariables});
        auto choice=data.RegisterStruct<UiChoice>();
        choice.RegisterMember("index",&UiChoice::index);
        choice.RegisterMember("text",&UiChoice::text);
        choice.RegisterMember("rml",&UiChoice::rml);
        choice.RegisterMember("id",&UiChoice::id);
        choice.RegisterMember("reason",&UiChoice::reason);
        choice.RegisterMember("enabled",&UiChoice::enabled);
        choice.RegisterMember("image",&UiChoice::image);
        choice.RegisterMember("alt",&UiChoice::alt);
        data.RegisterArray<std::vector<UiChoice>>();
        auto row=data.RegisterStruct<UiListRow>();
        row.RegisterMember("id",&UiListRow::id);
        row.RegisterMember("title",&UiListRow::title);
        row.RegisterMember("text",&UiListRow::text);
        row.RegisterMember("image",&UiListRow::image);
        row.RegisterMember("action",&UiListRow::action);
        row.RegisterMember("delete_action",&UiListRow::deleteAction);
        row.RegisterMember("selected",&UiListRow::selected);
        row.RegisterMember("disabled",&UiListRow::disabled);
        data.RegisterArray<std::vector<UiListRow>>();
        data.Bind("rows",&state.rows);
        data.Bind("save_slots",&state.saveSlots);
        data.Bind("item_containers",&state.itemContainers);
        data.Bind("item_menu",&state.itemMenu);
        data.Bind("recipes",&state.recipes);
        data.Bind("craft_queue",&state.craftQueue);
        data.Bind("quest_objectives",&state.questObjectives);
        auto history=data.RegisterStruct<UiNovelHistoryEntry>();
        history.RegisterMember("speaker",&UiNovelHistoryEntry::speaker);
        history.RegisterMember("text",&UiNovelHistoryEntry::text);
        history.RegisterMember("rml",&UiNovelHistoryEntry::rml);
        history.RegisterMember("choice",&UiNovelHistoryEntry::choice);
        data.RegisterArray<std::vector<UiNovelHistoryEntry>>();
        data.Bind("novel_history",&state.novelHistory);
        auto message=data.RegisterStruct<UiNovelMessage>();
        message.RegisterMember("speaker",&UiNovelMessage::speaker);
        message.RegisterMember("text",&UiNovelMessage::text);
        message.RegisterMember("rml",&UiNovelMessage::rml);
        message.RegisterMember("avatar",&UiNovelMessage::avatar);
        message.RegisterMember("choice",&UiNovelMessage::choice);
        message.RegisterMember("outgoing",&UiNovelMessage::outgoing);
        data.RegisterArray<std::vector<UiNovelMessage>>();
        data.Bind("novel_messages",&state.novelMessages);
        auto actor=data.RegisterStruct<UiNovelActor>();
        actor.RegisterMember("id",&UiNovelActor::id);
        actor.RegisterMember("image",&UiNovelActor::image);
        actor.RegisterMember("portrait",&UiNovelActor::portrait);
        actor.RegisterMember("x",&UiNovelActor::x);
        actor.RegisterMember("y",&UiNovelActor::y);
        actor.RegisterMember("opacity",&UiNovelActor::opacity);
        actor.RegisterMember("lift",&UiNovelActor::lift);
        data.RegisterArray<std::vector<UiNovelActor>>();
        data.Bind("novel_actors",&state.novelActors);
        data.Bind("novel_playback_available",&state.novelPlaybackAvailable);
        data.Bind("novel_auto",&state.novelAuto);
        data.Bind("novel_skip",&state.novelSkip);
        data.Bind("novel_can_skip",&state.novelCanSkip);
        data.Bind("novel_can_rollback",&state.novelCanRollback);
        data.Bind("menu_notice",&state.menuNotice);
        data.Bind("saving_slots",&state.savingSlots);
        data.Bind("can_save_novel",&state.canSaveNovel);
        data.Bind("has_save_menu",&state.hasSaveMenu);
        data.Bind("has_settings_menu",&state.hasSettingsMenu);
        data.Bind("has_history_menu",&state.hasHistoryMenu);
        data.Bind("has_novel_endings",&state.hasNovelEndings);
        data.Bind("has_novel_routes",&state.hasNovelRoutes);
        data.Bind("novel_route_map",&state.novelRouteMap);
        data.Bind("novel_instant_text",&state.novelInstantText);
        data.Bind("novel_endings_seen",&state.novelEndingsSeen);
        data.Bind("novel_endings_total",&state.novelEndingsTotal);
        data.Bind("novel_completed_runs",&state.novelCompletedRuns);
        data.Bind("text_size",&state.textSize);
        data.Bind("master_volume",&state.masterVolume);
        auto slot=data.RegisterStruct<UiItemSlot>();
        slot.RegisterMember("index",&UiItemSlot::index);
        slot.RegisterMember("count",&UiItemSlot::count);
        slot.RegisterMember("id",&UiItemSlot::id);
        slot.RegisterMember("name",&UiItemSlot::name);
        slot.RegisterMember("label",&UiItemSlot::label);
        slot.RegisterMember("icon",&UiItemSlot::icon);
        slot.RegisterMember("focused",&UiItemSlot::focused);
        slot.RegisterMember("selected",&UiItemSlot::selected);
        slot.RegisterMember("destination",&UiItemSlot::destination);
        slot.RegisterMember("context_menu",&UiItemSlot::contextMenu);
        slot.RegisterMember("container",&UiItemSlot::container);
        slot.RegisterMember("drop_key",&UiItemSlot::dropKey);
        slot.RegisterMember("action",&UiItemSlot::action);
        slot.RegisterMember("description",&UiItemSlot::description);
        slot.RegisterMember("category",&UiItemSlot::category);
        slot.RegisterMember("quality",&UiItemSlot::quality);
        slot.RegisterMember("weight",&UiItemSlot::weight);
        data.RegisterArray<std::vector<UiItemSlot>>();
        data.Bind("carried_items",&state.carriedItems);
        data.Bind("equipment",&state.equipment);
        data.Bind("item_slots",&state.itemSlots);
        data.Bind("game_day",&state.gameDay);
        data.Bind("day_phase",&state.dayPhase);
        data.Bind("day_seconds",&state.daySeconds);
        data.Bind("inventory_available",&state.inventoryAvailable);
        data.Bind("inventory_open",&state.inventoryOpen);
        data.Bind("inventory_can_use",&state.inventoryCanUse);
        data.Bind("inventory_description",&state.inventoryDescription);
        data.Bind("inventory_notice",&state.inventoryNotice);
        data.Bind("lives",&state.lives);
        data.Bind("orbs",&state.orbs);
        data.Bind("has_lives",&state.hasLives);
        data.Bind("has_orbs",&state.hasOrbs);
        data.Bind("stars",&state.stars);
        data.Bind("has_stars",&state.hasStars);
        data.RegisterArray<std::vector<int>>();
        data.Bind("life_slots",&state.lifeSlots);
        data.Bind("encounter",&state.encounter);
        data.Bind("in_novel",&state.inNovel);
        data.Bind("language_badge",&languageBadge);
        data.Bind("language_menu",&languageMenu);
        data.Bind("title",&state.title);
        data.Bind("speaker",&state.speaker);
        data.Bind("text",&state.text);
        data.Bind("novel_text_rml",&state.novelTextRml);
        data.Bind("portrait",&state.portrait);
        data.Bind("novel_background",&state.novelBackground);
        data.Bind("novel_previous_background",&state.novelPreviousBackground);
        data.Bind("novel_previous_background_opacity",&state.novelPreviousBackgroundOpacity);
        data.Bind("novel_background_shade",&state.novelBackgroundShade);
        data.Bind("novel_left",&state.novelLeft);
        data.Bind("novel_center",&state.novelCenter);
        data.Bind("novel_right",&state.novelRight);
        data.Bind("novel_chat_title",&state.novelChatTitle);
        data.Bind("novel_left_portrait",&state.novelLeftPortrait);
        data.Bind("novel_center_portrait",&state.novelCenterPortrait);
        data.Bind("novel_right_portrait",&state.novelRightPortrait);
        data.Bind("novel_left_speaking",&state.novelLeftSpeaking);
        data.Bind("novel_center_speaking",&state.novelCenterSpeaking);
        data.Bind("novel_right_speaking",&state.novelRightSpeaking);
        data.Bind("novel_left_lift",&state.novelLeftLift);
        data.Bind("novel_center_lift",&state.novelCenterLift);
        data.Bind("novel_right_lift",&state.novelRightLift);
        data.Bind("novel_fullscreen",&state.novelFullscreen);
        data.Bind("novel_radio",&state.novelRadio);
        data.Bind("novel_input",&state.novelInput);
        data.Bind("novel_title_card",&state.novelTitleCard);
        data.Bind("novel_choice_countdown",&state.novelChoiceCountdown);
        data.Bind("novel_input_draft",&state.novelInputDraft);
        data.Bind("choices",&state.choices);
        data.Bind("can_continue",&state.canContinue);
        data.Bind("can_resume",&state.canResume);
        data.BindEventCallback("choose",[this](Rml::DataModelHandle,Rml::Event&,const Rml::VariantList& args) {
            if (args.size()==1) actions.push_back("ui.choose "+std::to_string(args.front().Get<int>()));
        });
        data.BindEventCallback("edit_novel_input",[this](Rml::DataModelHandle,Rml::Event& event,const Rml::VariantList&) {
            actions.push_back("novel.edit "+event.GetParameter<Rml::String>("value",{}));
        });
        data.BindEventCallback("submit_novel_input",[this](Rml::DataModelHandle,Rml::Event&,const Rml::VariantList&) {
            actions.push_back("novel.submit "+state.novelInputDraft);
        });
        data.BindEventCallback("inventory_slot",[this](Rml::DataModelHandle,Rml::Event&,const Rml::VariantList& args) {
            if (args.size()==1) actions.push_back("inventory.slot "+std::to_string(args.front().Get<int>()));
        });
        model=data.GetModelHandle();
        context->AddEventListener("click",this);
        context->AddEventListener("dragdrop",this);
    }
    ~Impl() override {
        Rml::RemoveContext(contextId);
        Rml::ReleaseRenderManagers();
    }

    void ProcessEvent(Rml::Event& event) override {
        if (disabledAction(event.GetTargetElement())) return;
        if (event.GetType()=="dragdrop") {
            const auto slot=[](Rml::Element* element) {
                for (;element;element=element->GetParentNode()) {
                    const auto key=element->GetAttribute<Rml::String>("data-inventory-slot",{});
                    if (!key.empty()) return key;
                }
                return Rml::String{};
            };
            const auto from=slot(static_cast<Rml::Element*>(event.GetParameter<void*>("drag_element",nullptr)));
            const auto to=slot(event.GetTargetElement());
            if (!from.empty() && !to.empty() && from!=to) actions.push_back("items.move "+from+" "+to);
            return;
        }
        for (auto* element=event.GetTargetElement();element;element=element->GetParentNode()) {
            const auto action=element->GetAttribute<Rml::String>("data-action",{});
            if (!action.empty() && element->IsVisible() && !element->HasAttribute("disabled")) {
                if (action=="close_ui self") {
                    for (const auto& [id,document]:documents)
                        if (document==element->GetOwnerDocument() && id.starts_with("hud:"))
                            actions.push_back("close_ui "+id.substr(4));
                } else actions.push_back(action);
                break;
            }
        }
    }

    bool itemContext(Rml::Element* element) {
        if (disabledAction(element)) return false;
        for (;element;element=element->GetParentNode()) {
            const auto key=element->GetAttribute<Rml::String>("data-inventory-slot",{});
            if (key.empty() || !element->IsVisible(true)) continue;
            element->Focus();
            actions.push_back("items.context "+key);
            return true;
        }
        return false;
    }

    std::vector<Rml::ElementDocument*> layers() const {
        std::vector<Rml::ElementDocument*> result;
        for (int i=context->GetNumDocuments()-1;i>=0;--i) result.push_back(context->GetDocument(i));
        std::ranges::stable_sort(result,std::greater{},[](const auto* doc){ return doc->GetZIndex(); });
        return result;
    }

    Rml::ElementDocument* modalLayer() const {
        for (auto* document : layers()) if (document->IsModal() && document->IsVisible()) return document;
        return nullptr;
    }

    Rml::Element* element(const std::string& id,bool design=false,const std::string& documentId={}) const {
        if (id.empty()) return nullptr;
        auto candidates=layers();
        if (!documentId.empty()) {
            const auto found=documents.find(documentId);
            if (found==documents.end()) return nullptr;
            candidates={found->second};
        }
        for (auto* doc : candidates) {
            auto* exact=doc->GetElementById(id);
            if (exact && (!design || exact->IsVisible(true))) return exact;
            if (!design) continue;
            Rml::Element* first=nullptr;
            visitElements(doc,[&](Rml::Element* part){
                if (!first && part->GetAttribute<Rml::String>("data-cn-design-id",{})==id && part->IsVisible(true))
                    first=part;
            });
            if (first) return first;
        }
        return nullptr;
    }
};

void applyRpgUiVariables(UiState& state,const Json& game,const Json& scene,const std::string& encounterName) {
    const auto value=[&](std::string_view name) -> const Json& {
        static const Json missing;
        if (const auto found=scene.find(name); found!=scene.end()) return *found;
        if (const auto found=game.find(name); found!=game.end()) return *found;
        return missing;
    };
    state.rows.clear();
    const auto& rows=value("ui_rows");
    if (rows.is_array()) for (const auto& entry : rows) {
        if (!entry.is_object()) continue;
        const auto str=[&](const char* key) {
            const auto part=entry.find(key);
            return part==entry.end() || !part->is_string()?std::string{}:part->get<std::string>();
        };
        state.rows.push_back({str("id"),str("title"),str("text"),str("image"),str("action"),
                             entry.contains("selected") && entry["selected"]==true,
                             entry.contains("disabled") && entry["disabled"]==true});
    }
    const auto& lives=value("lives");
    const auto& orbs=value("orbs");
    const auto& stars=value("stars");
    const auto& capacity=value("max_lives");
    state.hasLives=lives.is_number_integer();
    state.hasOrbs=orbs.is_number_integer();
    state.hasStars=stars.is_number_integer();
    state.lives=state.hasLives?lives.get<int>():0;
    state.orbs=state.hasOrbs?orbs.get<int>():0;
    state.stars=state.hasStars?stars.get<int>():0;
    if (state.hasLives) {
        const auto count=std::clamp(capacity.is_number_integer()?capacity.get<int>():std::max(5,state.lives),0,100);
        state.lifeSlots.assign(count,0);
        std::fill_n(state.lifeSlots.begin(),std::clamp(state.lives,0,count),1);
    } else state.lifeSlots.clear();
    const auto& encounter=value("encounter");
    state.encounter=encounter.is_string()?encounter.get<std::string>():encounterName;
}

Json uiTranslations(const fs::path& root,const std::string& language,const std::string& fallback) {
    auto result=Json::object();
    const auto load=[&](const std::string& tag) {
        const auto path=root/"Assets/Locales"/(tag+".json");
        if (!fs::is_regular_file(path) || !containsPath(root,path)) return;
        const auto strings=readJson(path);
        if (!strings.is_object()) throw std::runtime_error("Locale must contain a string map: "+tag);
        for (const auto& [key,value]:strings.items()) {
            if (!value.is_string()) throw std::runtime_error("Invalid translation for "+key+" in "+tag);
            result[key]=value;
        }
    };
    const auto add=[&](const std::string& tag) {
        if (tag.empty()) return;
        if (tag.size()>63 || tag.front()=='-' || tag.back()=='-' || tag.find("--")!=tag.npos ||
            tag.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-")!=std::string::npos)
            throw std::runtime_error("Invalid locale");
        for (auto split=tag.find('-');split!=tag.npos;split=tag.find('-',split+1)) load(tag.substr(0,split));
        load(tag);
    };
    if (fallback!=language) add(fallback);
    add(language);
    return result;
}

fs::path bundledUiFonts() {
    const auto* location=SDL_GetBasePath();
    if (!location) return {};
    const std::string bytes(location);
    const auto base=fs::path(std::u8string(bytes.begin(),bytes.end()));
    for (const auto& fonts : {base/"Fonts/UI",base/"Resources/Fonts/UI",base/"../Resources/Fonts/UI"})
        if (fs::is_regular_file(fonts/"fonts.json")) return fs::weakly_canonical(fonts);
    return {};
}

ResponsiveUi::ResponsiveUi(SDL_Renderer* renderer,const fs::path& root,const fs::path& font)
    :impl_(std::make_unique<Impl>(renderer,root,font)) {}
ResponsiveUi::~ResponsiveUi()=default;

void ResponsiveUi::open(std::string id,const UiDocument& document,bool takeFocus) {
    auto& ui=*impl_;
    const FileScope files(ui.root,ui.sources,ui.diagnostics);
    auto markup=renderableUiMarkup(document);
    // Match RmlUi's StreamFile path encoding when supplying a document from memory.
    const auto source=Rml::StringUtilities::Replace(utf8(fs::weakly_canonical(document.path)),':','|');
    auto* loaded=ui.context->LoadDocumentFromMemory(markup,source);
    if (!loaded) throw std::runtime_error("RmlUi could not open "+utf8(document.path));
    close(id);
    const auto focusDocument=takeFocus || ui.documents.empty() || document.modal;
    ui.documents.emplace(id,loaded);
    ui.documentMarkup.emplace(id,std::move(markup));
    if (document.frame) {
        ui.frames.emplace(id,*document.frame);
        const auto dimensions=ui.context->GetDimensions();
        ui.layoutFrame(id,*document.frame,dimensions.x,dimensions.y);
    }
    loaded->SetProperty("z-index",std::to_string(document.order));
    if (!ui.language.empty() && !loaded->HasAttribute("lang")) loaded->SetAttribute("lang",ui.language);
    if (ui.translate)
        visitElements(loaded,[&](Rml::Element* element) {
            const auto key=element->GetAttribute<Rml::String>("data-loc",{});
            if (key.empty()) return;
            const auto value=ui.translate(key);
            if (value!=key) {
                auto* text=element->GetFirstChild();
                if (text && text->HasAttribute("data-cn-text-content")) element=text;
                element->SetInnerRML(Rml::StringUtilities::EncodeRml(value));
            }
        });
    loaded->Show(document.modal?Rml::ModalFlag::Modal:Rml::ModalFlag::None,
                 focusDocument?Rml::FocusFlag::Auto:Rml::FocusFlag::None);
    useLanguageFaces(loaded,{});
    if (focusDocument && !document.focus.empty())
        if (auto* target=loaded->GetElementById(document.focus)) target->Focus();
}

void ResponsiveUi::close(const std::string& id) {
    auto& ui=*impl_;
    const auto found=ui.documents.find(id);
    if (found==ui.documents.end()) return;
    found->second->Close();
    ui.documents.erase(found);
    ui.documentMarkup.erase(id);
    ui.frames.erase(id);
    ui.viewports.erase(id);
    ui.cameras.erase(id);
}

void ResponsiveUi::setViewport(const std::string& id,ScreenViewport viewport) {
    auto& ui=*impl_;
    if (!ui.documents.contains(id)) return;
    ui.viewports[id]=viewport;
    const auto dimensions=ui.context->GetDimensions();
    const auto [frame,inserted]=ui.frames.try_emplace(id);
    ui.layoutFrame(id,frame->second,dimensions.x,dimensions.y);
}

void ResponsiveUi::setCameraLayer(const std::string& id,int order,ScreenViewport viewport,SDL_Texture* texture) {
    auto& ui=*impl_;
    if (const auto found=ui.cameras.find(id);found!=ui.cameras.end()) {
        found->second->texture=texture;
        return;
    }
    constexpr auto markup="<rml><body><cn-camera-pass id='pass' style='display:block;width:100%;height:100%;'/></body></rml>";
    auto* document=ui.context->LoadDocumentFromMemory(markup,"cn-camera-pass.rml");
    if (!document) throw std::runtime_error("Could not compose the camera viewport");
    auto* pass=static_cast<ScreenCameraElement*>(document->GetElementById("pass"));
    pass->renderer=ui.renderer;
    pass->texture=texture;
    ui.documents.emplace(id,document);
    ui.cameras.emplace(id,pass);
    document->SetProperty("z-index",std::to_string(order));
    setViewport(id,viewport);
    document->Show(Rml::ModalFlag::None,Rml::FocusFlag::None);
}

void ResponsiveUi::setModal(const std::string& id,bool modal) {
    const auto found=impl_->documents.find(id);
    if (found!=impl_->documents.end() && found->second->IsModal()!=modal)
        found->second->Show(modal?Rml::ModalFlag::Modal:Rml::ModalFlag::None,Rml::FocusFlag::None);
}

void ResponsiveUi::focusHighestModal() {
    auto* document=impl_->modalLayer();
    const auto* focus=impl_->context->GetFocusElement();
    if (document && (!focus || focus->GetOwnerDocument()!=document)) document->GetFocusLeafNode()->Focus();
}

void ResponsiveUi::focusNovelInput() {
    auto& ui=*impl_;
    for (auto* document:ui.layers()) {
        if (auto* input=document->GetElementById("novel-answer");input && input->IsVisible(true)) {
            input->Focus();
            return;
        }
    }
}

void ResponsiveUi::clear() {
    auto& ui=*impl_;
    ui.context->UnloadAllDocuments();
    ui.frames.clear();
    ui.viewports.clear();
    ui.cameras.clear();
    ui.documents.clear();
    ui.documentMarkup.clear();
    ui.actions.clear();
    ui.languageMenu=false;
    ui.model.DirtyVariable("language_menu");
}
bool ResponsiveUi::empty() const { return impl_->documents.empty(); }
void ResponsiveUi::setSourceOverrides(UiSources sources) {
    // Previews in this process may load the same stylesheet path with different in-memory contents.
    Rml::Factory::ClearStyleSheetCache();
    Rml::Factory::ClearTemplateCache();
    impl_->sources=std::move(sources);
}

std::vector<std::string> ResponsiveUi::reloadStyleOverrides(UiSources sources) {
    auto& ui=*impl_;
    std::vector<std::string> diagnostics;
    const FileScope files(ui.root,sources,diagnostics);
    Rml::Factory::ClearStyleSheetCache();
    Rml::Factory::ClearTemplateCache();
    std::vector<std::pair<Rml::ElementDocument*,Rml::SharedPtr<Rml::StyleSheetContainer>>> prepared;
    for (const auto& [id,markup]:ui.documentMarkup) {
        auto* document=ui.documents.at(id);
        auto* candidate=ui.context->LoadDocumentFromMemory(markup,document->GetSourceURL());
        if (!candidate) {
            diagnostics.push_back("Could not reload styles for "+document->GetSourceURL());
            break;
        }
        Rml::SharedPtr<Rml::StyleSheetContainer> styles;
        if (const auto* parsed=candidate->GetStyleSheetContainer()) {
            styles=std::make_shared<Rml::StyleSheetContainer>();
            styles->MergeStyleSheetContainer(*parsed);
        }
        candidate->Close();
        prepared.emplace_back(document,std::move(styles));
    }
    if (diagnostics.empty()) {
        for (auto& [document,styles]:prepared) document->SetStyleSheetContainer(std::move(styles));
        ui.sources=std::move(sources);
    } else {
        Rml::Factory::ClearStyleSheetCache();
        Rml::Factory::ClearTemplateCache();
    }
    return diagnostics;
}
void ResponsiveUi::setLanguage(std::string language) {
    // The shaper's language map uses primary BCP 47 tags. Explicit RML lang and dir still apply.
    impl_->language=language.substr(0,language.find('-'));
    impl_->languageBadge=impl_->language.empty()?"en":impl_->language;
    std::transform(impl_->languageBadge.begin(),impl_->languageBadge.end(),impl_->languageBadge.begin(),
                   [](unsigned char ch){ return static_cast<char>(std::toupper(ch)); });
    impl_->model.DirtyVariable("language_badge");
}

void ResponsiveUi::setTranslations(std::function<std::string(const std::string&)> translate) {
    impl_->translate=std::move(translate);
}

void ResponsiveUi::setState(const UiState& state) {
    auto& ui=*impl_;
    const auto set=[&](const char* name,auto& target,const auto& value) {
        if (target==value) return;
        target=value;
        ui.model.DirtyVariable(name);
    };
    set("lives",ui.state.lives,state.lives);
    set("orbs",ui.state.orbs,state.orbs);
    set("has_lives",ui.state.hasLives,state.hasLives);
    set("has_orbs",ui.state.hasOrbs,state.hasOrbs);
    set("stars",ui.state.stars,state.stars);
    set("has_stars",ui.state.hasStars,state.hasStars);
    set("life_slots",ui.state.lifeSlots,state.lifeSlots);
    set("encounter",ui.state.encounter,state.encounter);
    set("in_novel",ui.state.inNovel,state.inNovel);
    set("title",ui.state.title,state.title);
    set("speaker",ui.state.speaker,state.speaker);
    set("text",ui.state.text,state.text);
    set("novel_text_rml",ui.state.novelTextRml,state.novelTextRml);
    set("portrait",ui.state.portrait,state.portrait);
    set("novel_background",ui.state.novelBackground,state.novelBackground);
    set("novel_previous_background",ui.state.novelPreviousBackground,state.novelPreviousBackground);
    set("novel_previous_background_opacity",ui.state.novelPreviousBackgroundOpacity,state.novelPreviousBackgroundOpacity);
    set("novel_background_shade",ui.state.novelBackgroundShade,state.novelBackgroundShade);
    set("novel_left",ui.state.novelLeft,state.novelLeft);
    set("novel_center",ui.state.novelCenter,state.novelCenter);
    set("novel_right",ui.state.novelRight,state.novelRight);
    set("novel_chat_title",ui.state.novelChatTitle,state.novelChatTitle);
    set("novel_left_portrait",ui.state.novelLeftPortrait,state.novelLeftPortrait);
    set("novel_center_portrait",ui.state.novelCenterPortrait,state.novelCenterPortrait);
    set("novel_right_portrait",ui.state.novelRightPortrait,state.novelRightPortrait);
    set("novel_left_speaking",ui.state.novelLeftSpeaking,state.novelLeftSpeaking);
    set("novel_center_speaking",ui.state.novelCenterSpeaking,state.novelCenterSpeaking);
    set("novel_right_speaking",ui.state.novelRightSpeaking,state.novelRightSpeaking);
    set("novel_left_lift",ui.state.novelLeftLift,state.novelLeftLift);
    set("novel_center_lift",ui.state.novelCenterLift,state.novelCenterLift);
    set("novel_right_lift",ui.state.novelRightLift,state.novelRightLift);
    set("novel_fullscreen",ui.state.novelFullscreen,state.novelFullscreen);
    set("novel_radio",ui.state.novelRadio,state.novelRadio);
    set("novel_input",ui.state.novelInput,state.novelInput);
    set("novel_title_card",ui.state.novelTitleCard,state.novelTitleCard);
    set("novel_choice_countdown",ui.state.novelChoiceCountdown,state.novelChoiceCountdown);
    set("novel_input_draft",ui.state.novelInputDraft,state.novelInputDraft);
    set("choices",ui.state.choices,state.choices);
    set("rows",ui.state.rows,state.rows);
    set("save_slots",ui.state.saveSlots,state.saveSlots);
    set("item_containers",ui.state.itemContainers,state.itemContainers);
    set("item_menu",ui.state.itemMenu,state.itemMenu);
    set("recipes",ui.state.recipes,state.recipes);
    set("craft_queue",ui.state.craftQueue,state.craftQueue);
    set("quest_objectives",ui.state.questObjectives,state.questObjectives);
    set("item_slots",ui.state.itemSlots,state.itemSlots);
    set("game_day",ui.state.gameDay,state.gameDay);
    set("day_phase",ui.state.dayPhase,state.dayPhase);
    set("day_seconds",ui.state.daySeconds,state.daySeconds);
    set("novel_history",ui.state.novelHistory,state.novelHistory);
    set("novel_messages",ui.state.novelMessages,state.novelMessages);
    set("novel_actors",ui.state.novelActors,state.novelActors);
    set("novel_playback_available",ui.state.novelPlaybackAvailable,state.novelPlaybackAvailable);
    set("novel_auto",ui.state.novelAuto,state.novelAuto);
    set("novel_skip",ui.state.novelSkip,state.novelSkip);
    set("novel_can_skip",ui.state.novelCanSkip,state.novelCanSkip);
    set("novel_can_rollback",ui.state.novelCanRollback,state.novelCanRollback);
    set("menu_notice",ui.state.menuNotice,state.menuNotice);
    set("saving_slots",ui.state.savingSlots,state.savingSlots);
    set("can_save_novel",ui.state.canSaveNovel,state.canSaveNovel);
    set("has_save_menu",ui.state.hasSaveMenu,state.hasSaveMenu);
    set("has_settings_menu",ui.state.hasSettingsMenu,state.hasSettingsMenu);
    set("has_history_menu",ui.state.hasHistoryMenu,state.hasHistoryMenu);
    set("has_novel_endings",ui.state.hasNovelEndings,state.hasNovelEndings);
    set("has_novel_routes",ui.state.hasNovelRoutes,state.hasNovelRoutes);
    set("novel_route_map",ui.state.novelRouteMap,state.novelRouteMap);
    set("novel_instant_text",ui.state.novelInstantText,state.novelInstantText);
    set("novel_endings_seen",ui.state.novelEndingsSeen,state.novelEndingsSeen);
    set("novel_endings_total",ui.state.novelEndingsTotal,state.novelEndingsTotal);
    set("novel_completed_runs",ui.state.novelCompletedRuns,state.novelCompletedRuns);
    set("text_size",ui.state.textSize,state.textSize);
    set("master_volume",ui.state.masterVolume,state.masterVolume);
    set("can_continue",ui.state.canContinue,state.canContinue);
    set("can_resume",ui.state.canResume,state.canResume);
    set("carried_items",ui.state.carriedItems,state.carriedItems);
    set("equipment",ui.state.equipment,state.equipment);
    set("inventory_available",ui.state.inventoryAvailable,state.inventoryAvailable);
    set("inventory_open",ui.state.inventoryOpen,state.inventoryOpen);
    set("inventory_can_use",ui.state.inventoryCanUse,state.inventoryCanUse);
    set("inventory_description",ui.state.inventoryDescription,state.inventoryDescription);
    set("inventory_notice",ui.state.inventoryNotice,state.inventoryNotice);
}

void ResponsiveUi::setVariables(const Json& game,const Json& scene) {
    auto& ui=*impl_;
    if (ui.gameVariables!=game) {
        ui.gameVariables=game;
        ui.model.DirtyVariable("game_vars");
    }
    if (ui.sceneVariables!=scene) {
        ui.sceneVariables=scene;
        ui.model.DirtyVariable("scene_vars");
    }
}

std::string novelImage(const Project& project,const std::string& path) {
    return path.empty()?std::string{}:"/"+project.asset(path).lexically_normal().lexically_relative(project.root()).generic_string();
}

static std::string novelPortrait(const Project& project,const NovelCast& cast,const std::string& id,const std::string& sprite) {
    if (sprite.empty()) return {};
    if (const auto actor=cast.characters.find(id);actor!=cast.characters.end()) {
        const auto pose=actor->second.poses.find(fs::path(sprite).lexically_normal().generic_string());
        if (pose!=actor->second.poses.end()) return novelImage(project,pose->second);
        if (!actor->second.portrait.empty()) return novelImage(project,actor->second.portrait);
    }
    return novelImage(project,sprite);
}

UiNovelActor novelActor(const Project& project,const NovelPlacedActor& actor,const NovelCast& cast) {
    return {actor.id,novelImage(project,actor.image),actor.position.x,actor.position.y,1.f,0.f,actor.position.layer,
            novelPortrait(project,cast,actor.id,actor.image)};
}

void applyNovelFrame(UiState& state,const Project& project,const NovelFrame& frame,NovelMode mode,
                     const std::function<std::string(const std::string&)>& translate,const NovelCast& cast,
                     const std::function<NovelText(const std::string&,const std::string&)>& translateLine) {
    const auto speaking=[&](std::size_t slot) {
        return !frame.speakerId.empty() && frame.speakerId==frame.actors[slot];
    };
    state.inNovel=true;
    state.speaker=translate(frame.speaker);
    auto text=translateLine?translateLine(frame.text,frame.textKey):formatNovelLiteral(translate(frame.text));
    state.text=std::move(text.plain);
    state.novelTextRml=std::move(text.rml);
    state.portrait=novelImage(project,frame.portrait);
    state.novelBackground=novelImage(project,frame.background);
    state.novelLeft=novelImage(project,frame.sprites[0]);
    state.novelCenter=novelImage(project,frame.sprites[1]);
    state.novelRight=novelImage(project,frame.sprites[2]);
    state.novelActors.clear();
    for (const auto& actor:frame.placedActors) state.novelActors.push_back(novelActor(project,actor,cast));
    std::ranges::stable_sort(state.novelActors,{},&UiNovelActor::layer);
    state.novelChatTitle=cast.chatTitle.empty()?std::string{}:translate(cast.chatTitle);
    state.novelLeftPortrait=novelPortrait(project,cast,frame.actors[0],frame.sprites[0]);
    state.novelCenterPortrait=novelPortrait(project,cast,frame.actors[1],frame.sprites[1]);
    state.novelRightPortrait=novelPortrait(project,cast,frame.actors[2],frame.sprites[2]);
    state.novelLeftSpeaking=speaking(0);
    state.novelCenterSpeaking=speaking(1);
    state.novelRightSpeaking=speaking(2);
    state.novelFullscreen=mode==NovelMode::Fullscreen;
    state.novelRadio=mode==NovelMode::Overlay;
    state.canContinue=!state.novelRadio && frame.wait==NovelFrame::Wait::Line;
    state.novelInput=frame.wait==NovelFrame::Wait::Input;
    state.novelTitleCard=frame.titleCard;
    state.novelInputDraft=frame.inputDraft;
    state.choices.clear();
    for (std::size_t i=0;i<frame.choices.size();++i) {
        auto choice=translateLine?translateLine(frame.choices[i],frame.choiceKeys.at(i)):
            formatNovelLiteral(translate(frame.choices[i]));
        const auto& reason=frame.choiceReasons.at(i);
        auto displayReason=!reason.empty() && translateLine?
            translateLine(reason,frame.choiceIds.at(i)+".locked").plain:translate(reason);
        const auto& alt=frame.choiceAlts.at(i);
        auto description=alt.empty()?choice.plain:
            translateLine?translateLine(alt,frame.choiceKeys.at(i).empty()?std::string{}:frame.choiceIds.at(i)+".alt").plain:translate(alt);
        state.choices.push_back({int(i),std::move(choice.plain),std::move(choice.rml),frame.choiceIds.at(i),
                                 std::move(displayReason),frame.choiceEnabled.at(i),novelImage(project,frame.choiceImages.at(i)),
                                 std::move(description)});
    }
}

UiNovelMessage novelMessage(const Project& project,const NovelCast& cast,const NovelProgram& program,
                            const UiNovelHistoryEntry& entry,const std::function<std::string(const std::string&)>& translate,
                            const std::function<NovelText(const UiNovelHistoryEntry&)>& translateLine) {
    auto text=translateLine?translateLine(entry):formatNovelLiteral(translate(entry.text));
    UiNovelMessage message{translate(entry.speaker),std::move(text.plain),{},entry.choice,entry.choice,std::move(text.rml)};
    auto key=std::string_view(entry.speakerId);
    if (key.empty() && !entry.speaker.empty()) {
        // History written before speaker IDs can recover an unambiguous original name.
        for (const auto& [id,name]:program.characters) {
            if (name!=entry.speaker) continue;
            if (!key.empty()) return message;
            key=id;
        }
    }
    if (const auto found=cast.characters.find(key);found!=cast.characters.end()) {
        message.avatar=novelImage(project,found->second.avatar);
        message.outgoing=message.choice || found->second.outgoing;
    }
    return message;
}

void applyInventoryUi(UiState& state,const ItemCatalog& catalog,const Inventory& inventory,int focus,int selected,
                      const std::function<std::string(const std::string&)>& translate) {
    for (int i=0;i<Inventory::slotCount;++i) {
        const auto& item=inventory.slot(i);
        UiItemSlot view;
        view.index=i;
        view.count=item.count;
        view.id="inventory-slot-"+std::to_string(i);
        if (i>=Inventory::carried) view.label=translate(i==Inventory::head?"Head":"Hand");
        view.focused=i==focus;
        view.selected=i==selected;
        view.destination=inventory.canMove(catalog,selected,i);
        if (item.count>0) {
            const auto& definition=catalog.item(item.item);
            view.name=translate(definition.name);
            view.icon=definition.icon;
            if (i==(selected>=0?selected:focus)) {
                state.inventoryDescription=translate(definition.description);
                state.inventoryCanUse=definition.effect==ItemEffect::Heal || definition.effect==ItemEffect::Speed;
            }
        } else view.name=translate("Empty");
        (i<Inventory::carried?state.carriedItems:state.equipment).push_back(std::move(view));
    }
}

std::vector<std::size_t> ResponsiveUi::novelPageBoundaries(const NovelText& text,int width,int height,float density) {
    auto& ui=*impl_;
    const auto document=ui.documents.find("novel");
    auto* line=document==ui.documents.end()?nullptr:document->second->GetElementById("line");
    if (!line || !line->HasAttribute("novel-pages") || text.plain.empty()) return {};

    const FileScope files(ui.root,ui.sources,ui.diagnostics);
    if (ui.context->GetDimensions()!=Rml::Vector2i(width,height)) {
        ui.context->SetDimensions({width,height});
        for (const auto& [id,frame]:ui.frames) ui.layoutFrame(id,frame,width,height);
    }
    if (density>0.f && ui.context->GetDensityIndependentPixelRatio()!=density)
        ui.context->SetDensityIndependentPixelRatio(density);
    ui.context->Update();
    auto* panel=line->GetParentNode();
    const auto clusters=novelTextBoundaries(text,0,text.plain.size());
    std::vector<std::size_t> pages{0};
    const auto fits=[&](std::size_t start,std::size_t finish) {
        line->SetInnerRML(text.slice(clusters[start],clusters[finish]).rml);
        ui.context->Update();
        return panel->GetBox().GetSize(Rml::BoxArea::Border).y<=float(height)*.5f+.1f;
    };
    const auto whitespace=[&](std::size_t index) {
        return Rml::StringUtilities::IsWhitespace(text.plain[clusters[index]]);
    };
    const auto end=clusters.size()-1;
    auto manual=text.pageBreaks.begin();
    for (std::size_t start=0;start<end;) {
        while (manual!=text.pageBreaks.end() && *manual<=clusters[start]) ++manual;
        const auto limit=manual==text.pageBreaks.end()?end:
            static_cast<std::size_t>(std::ranges::lower_bound(clusters,*manual)-clusters.begin());
        std::size_t first=start+1,last=first;
        while (last<limit && fits(start,last)) {
            first=last;
            last=first+std::min(first-start,limit-first);
        }
        while (first<last) {
            const auto middle=first+(last-first+1)/2;
            if (fits(start,middle)) first=middle;
            else last=middle-1;
        }
        std::size_t cut=first;
        if (cut<limit) {
            auto word=cut;
            while (word>start && !whitespace(word-1)) --word;
            if (word>start && text.plain.find_first_not_of(" \t\r\n",clusters[start])<clusters[word])
                cut=word;
        }
        while (cut<limit && whitespace(cut)) ++cut;
        const bool hasText=text.plain.find_first_not_of(" \t\r\n",clusters[start])<clusters[cut];
        if (hasText || cut==end) pages.push_back(clusters[cut]);
        start=cut;
    }
    line->SetInnerRML(ui.state.novelTextRml);
    return pages;
}

void ResponsiveUi::render(int width,int height,float density,FrameProfile* profile) {
    auto& ui=*impl_;
    const FileScope files(ui.root,ui.sources,ui.diagnostics);
    if (ui.context->GetDimensions()!=Rml::Vector2i(width,height)) {
        ui.context->SetDimensions({width,height});
        for (const auto& [id,frame]:ui.frames) ui.layoutFrame(id,frame,width,height);
    }
    if (density>0.f && ui.context->GetDensityIndependentPixelRatio()!=density)
        ui.context->SetDensityIndependentPixelRatio(density);
    SDL_Rect previousClip{};
    const auto wasClipped=SDL_RenderClipEnabled(ui.renderer);
    SDL_GetRenderClipRect(ui.renderer,&previousClip);
    SDL_BlendMode previousBlend=SDL_BLENDMODE_NONE;
    SDL_GetRenderDrawBlendMode(ui.renderer,&previousBlend);
    SDL_SetRenderDrawBlendMode(ui.renderer,SDL_BLENDMODE_BLEND);
    ProfileTimer layoutTimer(profile?&profile->rmlLayoutMs:nullptr);
    ui.context->Update();
    // A nested grid may acquire a new width after its parent lays out.
    for (int pass=0;pass<8;++pass) {
        bool changed=false;
        for (const auto& [id,document] : ui.documents)
            visitElements(document,[&](Rml::Element* element){ changed=layoutGrid(element) || changed; });
        if (!changed) break;
        ui.context->Update();
    }
    layoutTimer.stop();
    {
        ProfileTimer renderTimer(profile?&profile->rmlRenderMs:nullptr);
        ui.backend.begin();
        ui.context->Render();
    }
    SDL_SetRenderClipRect(ui.renderer,wasClipped?&previousClip:nullptr);
    SDL_SetRenderDrawBlendMode(ui.renderer,previousBlend);
}

bool ResponsiveUi::pointer(const SDL_Event& event,SDL_FPoint position,SDL_Keymod keys) {
    auto& ui=*impl_;
    const auto flags=modifiers(keys);
    if (event.type==SDL_EVENT_WINDOW_MOUSE_LEAVE) { ui.context->ProcessMouseLeave(); return false; }
    ui.context->ProcessMouseMove(int(position.x),int(position.y),flags);
    auto* hit=ui.context->GetElementAtPoint({position.x,position.y});
    if (event.type==SDL_EVENT_MOUSE_BUTTON_DOWN || event.type==SDL_EVENT_MOUSE_WHEEL) {
        ui.lastInput={{"type",event.type==SDL_EVENT_MOUSE_WHEEL?"wheel":"pointer"},
                      {"target",hit?hit->GetAddress():Rml::String{}},{"position",{position.x,position.y}}};
    }
    if (event.type==SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button==SDL_BUTTON_RIGHT &&
        hit && ui.itemContext(hit)) return true;
    auto consumed=false;
    for (auto* element=hit;element;element=element->GetParentNode())
        if (inputControl(element) || element->GetAttribute<Rml::String>("data-input",{})=="capture") { consumed=true; break; }
    if (event.type==SDL_EVENT_MOUSE_WHEEL)
        return !ui.context->ProcessMouseWheel({-event.wheel.x,-event.wheel.y},flags) || consumed;
    if (event.type==SDL_EVENT_MOUSE_BUTTON_DOWN || event.type==SDL_EVENT_MOUSE_BUTTON_UP) {
        const auto button=event.button.button==SDL_BUTTON_LEFT?0:event.button.button==SDL_BUTTON_RIGHT?1:2;
        if (event.type==SDL_EVENT_MOUSE_BUTTON_DOWN) ui.context->ProcessMouseButtonDown(button,flags);
        else ui.context->ProcessMouseButtonUp(button,flags);
    }
    return consumed || !ui.actions.empty();
}

bool ResponsiveUi::key(const SDL_Event& event) {
    auto& ui=*impl_;
    if (event.type==SDL_EVENT_TEXT_INPUT)
        return !ui.context->ProcessTextInput(event.text.text);
    if (event.type!=SDL_EVENT_KEY_DOWN && event.type!=SDL_EVENT_KEY_UP) return false;
    if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat &&
        (event.key.scancode==SDL_SCANCODE_APPLICATION || (event.key.scancode==SDL_SCANCODE_F10 && (event.key.mod & SDL_KMOD_SHIFT))) &&
        ui.context->GetFocusElement() && ui.itemContext(ui.context->GetFocusElement())) return true;
    const auto id=keyId(event.key.scancode);
    auto* modal=ui.modalLayer();
    auto* focus=ui.context->GetFocusElement();
    if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat)
        ui.lastInput={{"type","key"},{"key",SDL_GetScancodeName(event.key.scancode)},
                      {"target",focus?focus->GetAddress():Rml::String{}}};
    const bool confirmFocusedButton=id==Rml::Input::KI_RETURN && modal && focus &&
        focus->GetOwnerDocument()==modal && focus->GetTagName()=="button" &&
        focus->IsVisible(true) && !disabledAction(focus);
    if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat &&
        !confirmFocusedButton &&
        !(event.key.mod & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        const auto shortcut=SDL_GetScancodeName(event.key.scancode);
        Rml::Element* target=nullptr;
        auto layers=ui.layers();
        if (modal) layers={modal};
        for (auto* document : layers) {
            if (target) break;
            visitElements(document,[&](Rml::Element* element) {
                if (!target && inputControl(element) && element->HasAttribute("data-key") &&
                    element->GetAttribute<Rml::String>("data-key",{})==shortcut &&
                    element->IsVisible(true) && !disabledAction(element)) target=element;
            });
        }
        if (target) { target->DispatchEvent(Rml::EventId::Click,{}); return true; }
    }
    if (event.type==SDL_EVENT_KEY_DOWN && focus && focus->GetAttribute<bool>("data-keyboard-scroll",false)) {
        const auto top=focus->GetScrollTop();
        const auto page=focus->GetClientHeight();
        switch (event.key.scancode) {
            case SDL_SCANCODE_UP: focus->SetScrollTop(top-24.f); return true;
            case SDL_SCANCODE_DOWN: focus->SetScrollTop(top+24.f); return true;
            case SDL_SCANCODE_PAGEUP: focus->SetScrollTop(top-page); return true;
            case SDL_SCANCODE_PAGEDOWN: focus->SetScrollTop(top+page); return true;
            case SDL_SCANCODE_HOME: focus->SetScrollTop(0.f); return true;
            case SDL_SCANCODE_END: focus->SetScrollTop(focus->GetScrollHeight()); return true;
            default: break;
        }
    }
    if (id==Rml::Input::KI_UNKNOWN) return false;
    const auto flags=modifiers(event.key.mod);
    const auto consumed=event.type==SDL_EVENT_KEY_DOWN?!ui.context->ProcessKeyDown(id,flags):!ui.context->ProcessKeyUp(id,flags);
    auto* focused=ui.context->GetFocusElement();
    if (event.type==SDL_EVENT_KEY_DOWN && id==Rml::Input::KI_TAB && focused) {
        for (auto* parent=focused->GetParentNode();parent;parent=parent->GetParentNode()) {
            if (parent->GetId()!="novel-choice-list") continue;
            focused->ScrollIntoView({Rml::ScrollAlignment::Nearest,Rml::ScrollAlignment::Nearest});
            break;
        }
    }
    const auto tag=focused?focused->GetTagName():Rml::String{};
    return (event.type==SDL_EVENT_KEY_DOWN && id==Rml::Input::KI_TAB) || consumed ||
        tag=="input" || tag=="textarea" || tag=="select";
}

std::vector<std::string> ResponsiveUi::takeActions() {
    if (!impl_->actions.empty()) impl_->lastAction=impl_->actions.back();
    return std::exchange(impl_->actions,{});
}
bool ResponsiveUi::activate(const std::string& elementId,const std::string& documentId) {
    auto* modal=impl_->modalLayer();
    auto* element=modal && documentId.empty()?modal->GetElementById(elementId):
        impl_->element(elementId,false,documentId);
    if (!inputControl(element) || !element->IsVisible(true) || disabledAction(element) ||
        (modal && element->GetOwnerDocument()!=modal)) return false;
    element->DispatchEvent(Rml::EventId::Click,{});
    return true;
}
std::optional<SDL_FRect> ResponsiveUi::bounds(const std::string& elementId,const std::string& documentId) const {
    auto* element=impl_->element(elementId,true,documentId);
    if (!element || !element->IsVisible(true)) return {};
    const auto point=element->GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto size=element->GetBox().GetSize(Rml::BoxArea::Border);
    return SDL_FRect{point.x,point.y,size.x,size.y};
}
std::optional<std::string> ResponsiveUi::hitId(SDL_FPoint position,bool layoutSelection) const {
    if (layoutSelection) {
        const auto find=[&](auto& self,Rml::Element* element)->Rml::Element* {
            if (!element->IsVisible()) return nullptr;
            for (int i=element->GetNumChildren()-1;i>=0;--i)
                if (auto* hit=self(self,element->GetChild(i))) return hit;
            if (element->GetId().empty() && !element->HasAttribute("data-cn-design-id")) return nullptr;
            const auto offset=element->GetAbsoluteOffset(Rml::BoxArea::Border);
            const auto dimensions=element->GetBox().GetSize(Rml::BoxArea::Border);
            const SDL_FRect rect{offset.x,offset.y,dimensions.x,dimensions.y};
            return SDL_PointInRectFloat(&position,&rect)?element:nullptr;
        };
        auto& context=*impl_->context;
        for (int i=context.GetNumDocuments()-1;i>=0;--i)
            if (auto* hit=find(find,context.GetDocument(i))) return hit->GetAttribute<Rml::String>("data-cn-design-id",hit->GetId());
        return {};
    }
    auto* element=impl_->context->GetElementAtPoint({position.x,position.y});
    for (;element;element=element->GetParentNode())
        if (!element->GetId().empty()) return element->GetId();
    return {};
}
std::optional<UiProperty> ResponsiveUi::property(const std::string& elementId,const std::string& name) const {
    auto* element=impl_->element(elementId,true);
    const auto* property=element?element->GetProperty(name):nullptr;
    if (!property) return {};
    UiProperty info;
    info.value=property->ToString();
    if (property->source) {
        info.file=property->source->path;
        info.selector=property->source->rule_name;
        info.line=property->source->line_number;
    }
    info.inlineStyle=element->GetLocalStyleProperties().contains(Rml::StyleSheetSpecification::GetPropertyId(name));
    return info;
}

std::optional<UiLayout> ResponsiveUi::layout(const std::string& elementId) const {
    auto* element=impl_->element(elementId,true);
    if (!element) return std::nullopt;
    const auto outer=element->GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto border=element->GetBox().GetSize(Rml::BoxArea::Border);
    const auto inner=element->GetAbsoluteOffset(Rml::BoxArea::Content);
    const auto content=element->GetBox().GetSize(Rml::BoxArea::Content);
    return UiLayout{{outer.x,outer.y,border.x,border.y},{inner.x,inner.y,content.x,content.y},
                    {std::max(0.f,element->GetScrollWidth()-element->GetClientWidth()),
                     std::max(0.f,element->GetScrollHeight()-element->GetClientHeight())}};
}

Json ResponsiveUi::inspect(std::optional<SDL_FPoint> point) const {
    const auto& ui=*impl_;
    const auto dimensions=ui.context->GetDimensions();
    auto* hit=point?ui.context->GetElementAtPoint({point->x,point->y}):nullptr;
    auto* focus=ui.context->GetFocusElement();
    Json result={{"size",{dimensions.x,dimensions.y}},{"density",ui.context->GetDensityIndependentPixelRatio()},
                 {"documents",Json::array()},{"lastInput",ui.lastInput},{"lastAction",ui.lastAction}};
    std::size_t visited=0;
    const auto element=[&](auto& self,Rml::Element* part,unsigned depth)->Json {
        ++visited;
        const auto origin=part->GetAbsoluteOffset(Rml::BoxArea::Border);
        const auto border=part->GetBox().GetSize(Rml::BoxArea::Border);
        const auto contentOrigin=part->GetAbsoluteOffset(Rml::BoxArea::Content);
        const auto content=part->GetBox().GetSize(Rml::BoxArea::Content);
        auto styles=Json::object();
        for (const auto* name:{"display","position","flex-direction","width","height","min-width","min-height",
                                "max-width","max-height","margin-left","margin-right","margin-top","margin-bottom",
                                "padding-left","padding-right","padding-top","padding-bottom","overflow-x","overflow-y",
                                "background-color","color","decorator"}) {
            const auto* property=part->GetProperty(name);
            if (!property) continue;
            auto entry=Json{{"value",property->ToString()}};
            if (property->source) entry.update({{"file",property->source->path},{"selector",property->source->rule_name},
                                                {"line",property->source->line_number}});
            entry["inline"]=part->GetLocalStyleProperties().contains(Rml::StyleSheetSpecification::GetPropertyId(name));
            styles[name]=std::move(entry);
        }
        auto attributes=Json::object();
        for (const auto& [key,value]:part->GetAttributes())
            if (key.starts_with("data-") || key=="class") attributes[key]=value.Get<Rml::String>();
        auto row=Json{{"id",part->GetId()},{"tag",part->GetTagName()},{"address",part->GetAddress()},
                      {"bounds",{origin.x,origin.y,border.x,border.y}},
                      {"content",{contentOrigin.x,contentOrigin.y,content.x,content.y}},
                      {"overflow",{std::max(0.f,part->GetScrollWidth()-part->GetClientWidth()),
                                    std::max(0.f,part->GetScrollHeight()-part->GetClientHeight())}},
                      {"visible",part->IsVisible(true)},{"focused",part==focus},{"picked",part==hit},
                      {"styles",std::move(styles)},{"attributes",std::move(attributes)},{"children",Json::array()}};
        for (int i=0;i<part->GetNumChildren() && depth<48 && visited<512;++i)
            row["children"].push_back(self(self,part->GetChild(i),depth+1));
        return row;
    };
    for (const auto& [id,document]:ui.documents) {
        if (visited>=512) break;
        result["documents"].push_back({{"id",id},{"activeModal",document==ui.modalLayer()},
                                       {"tree",element(element,document,0)}});
    }
    result["truncated"]=visited>=512;
    return result;
}

std::vector<std::string> ResponsiveUi::takeDiagnostics() { return std::exchange(impl_->diagnostics,{}); }

void ResponsiveUi::setPreviewState(const std::string& elementId,const std::string& state,bool instant) {
    if (auto* element=impl_->element(elementId,true)) {
        if (instant) element->SetProperty("transition","none");
        if (state.empty()) element->RemoveAttribute("data-cn-preview-state");
        else element->SetAttribute("data-cn-preview-state",state);
        for (const auto* name : {"hover","focus","active","disabled"}) element->SetPseudoClass(name,state==name);
    }
}

bool ResponsiveUi::append(const std::string& documentId,const std::string& parentId,const std::string& tag,
                          const std::map<std::string,std::string>& attributes,const std::string& text) {
    auto& ui=*impl_;
    const auto document=ui.documents.find(documentId);
    if (document==ui.documents.end()) return false;
    auto* parent=parentId.empty()?document->second:document->second->GetElementById(parentId);
    if (!parent) return false;
    auto element=document->second->CreateElement(tag);
    if (!element) return false;
    for (const auto& [key,value] : attributes) element->SetAttribute(key,value);
    if (!text.empty()) element->AppendChild(document->second->CreateTextNode(text));
    parent->AppendChild(std::move(element));
    return true;
}

}
