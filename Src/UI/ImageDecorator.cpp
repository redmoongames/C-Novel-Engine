#include "UI/ImageDecorator.hpp"

#include <RmlUi/Core.h>

#include <algorithm>
#include <array>
#include <sstream>

namespace cn {
namespace {

enum class Mode { Stretch, Fit, Fill, Tile, NineSlice };

std::array<int,4> readRect(const Rml::String& source) {
    std::array<int,4> values{};
    std::istringstream input(source);
    for (auto& value : values)
        if (!(input>>value) || value<0) return {};
    return values;
}

class ImageDecorator final : public Rml::Decorator {
public:
    ImageDecorator(Rml::Texture texture,Mode mode,std::array<int,4> region,std::array<int,4> slices)
        :mode_(mode),region_(region),slices_(slices) { AddTexture(texture); }

    Rml::DecoratorDataHandle GenerateElementData(Rml::Element* element,Rml::BoxArea area) const override {
        const auto textureSize=Rml::Vector2f(GetTexture().GetDimensions());
        if (textureSize.x<=0 || textureSize.y<=0) return emptyData();
        const auto box=element->GetRenderBox(area);
        const auto size=box.GetFillSize();
        if (size.x<=0 || size.y<=0) return emptyData();
        const auto offset=box.GetFillOffset();
        const auto color=element->GetComputedValues().image_color().ToPremultiplied(element->GetComputedValues().opacity());
        const auto density=Rml::ElementUtilities::GetDensityIndependentPixelRatio(element);
        Rml::Vector2f start{}, extent=textureSize;
        if (region_[2] && region_[3]) {
            start={float(region_[0]),float(region_[1])};
            extent={std::min(float(region_[2]),textureSize.x-start.x),
                    std::min(float(region_[3]),textureSize.y-start.y)};
            if (extent.x<=0 || extent.y<=0) return emptyData();
        }
        Rml::Mesh mesh;
        const auto quad=[&](Rml::Vector2f pos,Rml::Vector2f dest,Rml::Vector2f src,Rml::Vector2f span) {
            if (dest.x<=0 || dest.y<=0 || span.x<=0 || span.y<=0) return;
            auto first=start+src, last=first+span;
            if (region_[2] && region_[3]) {
                // Keep linear sampling inside the chosen atlas region, including single-pixel strips.
                for (int axis=0;axis<2;++axis) {
                    first[axis]=std::clamp(first[axis],start[axis]+.5f,start[axis]+extent[axis]-.5f);
                    last[axis]=std::clamp(last[axis],start[axis]+.5f,start[axis]+extent[axis]-.5f);
                }
            }
            Rml::MeshUtilities::GenerateQuad(mesh,offset+pos,dest,color,first/textureSize,last/textureSize);
        };
        switch (mode_) {
        case Mode::Stretch:
            quad({},size,{},extent);
            break;
        case Mode::Fit: {
            const auto dest=extent*std::min(size.x/extent.x,size.y/extent.y);
            quad((size-dest)/2.f,dest,{},extent);
            break;
        }
        case Mode::Fill: {
            const auto visible=size/std::max(size.x/extent.x,size.y/extent.y);
            quad({},size,(extent-visible)/2.f,visible);
            break;
        }
        case Mode::Tile: {
            // Keep the vertex count bounded even on very large canvases with tiny tile assets.
            const auto tile=extent*std::max({density,size.x/256.f,size.y/256.f});
            for (float y=0;y<size.y;y+=tile.y) {
                for (float x=0;x<size.x;x+=tile.x) {
                    const Rml::Vector2f dest{std::min(tile.x,size.x-x),std::min(tile.y,size.y-y)};
                    quad({x,y},dest,{},extent*(dest/tile));
                }
            }
            break;
        }
        case Mode::NineSlice: {
            const auto axis=[](float source,float dest,float near,float far,float scale) {
                // Preserve both sides proportionally when the source or destination is too small.
                const float sourceScale=near+far>source?source/(near+far):1.f;
                near*=sourceScale;
                far*=sourceScale;
                const float destScale=(near+far)*scale>dest?dest/(near+far):scale;
                return std::pair{std::array{0.f,near,source-far,source},
                                 std::array{0.f,near*destScale,dest-far*destScale,dest}};
            };
            const auto [sx,dx]=axis(extent.x,size.x,float(slices_[3]),float(slices_[1]),density);
            const auto [sy,dy]=axis(extent.y,size.y,float(slices_[0]),float(slices_[2]),density);
            for (int y=0;y<3;++y)
                for (int x=0;x<3;++x)
                    quad({dx[x],dy[y]},{dx[x+1]-dx[x],dy[y+1]-dy[y]},
                         {sx[x],sy[y]},{sx[x+1]-sx[x],sy[y+1]-sy[y]});
            break;
        }
        }
        if (mesh.vertices.empty()) return emptyData();
        return reinterpret_cast<Rml::DecoratorDataHandle>(
            new Rml::Geometry(element->GetRenderManager()->MakeGeometry(std::move(mesh))));
    }

    void ReleaseElementData(Rml::DecoratorDataHandle data) const override {
        delete reinterpret_cast<Rml::Geometry*>(data);
    }

    void RenderElement(Rml::Element* element,Rml::DecoratorDataHandle data) const override {
        const auto& geometry=*reinterpret_cast<const Rml::Geometry*>(data);
        if (geometry) geometry.Render(element->GetAbsoluteOffset(Rml::BoxArea::Border),GetTexture());
    }

private:
    static Rml::DecoratorDataHandle emptyData() {
        return reinterpret_cast<Rml::DecoratorDataHandle>(new Rml::Geometry);
    }

    Mode mode_;
    std::array<int,4> region_,slices_;
};

}

ImageDecoratorInstancer::ImageDecoratorInstancer() {
    source_=RegisterProperty("source","").AddParser("string").GetId();
    mode_=RegisterProperty("mode","stretch").AddParser("keyword","stretch, fit, fill, tile, nine-slice").GetId();
    sampling_=RegisterProperty("sampling","linear").AddParser("keyword","linear, nearest").GetId();
    region_=RegisterProperty("region","").AddParser("string").GetId();
    slices_=RegisterProperty("slices","").AddParser("string").GetId();
    RegisterShorthand("decorator","source, mode, sampling, region, slices",Rml::ShorthandType::RecursiveCommaSeparated);
}

Rml::SharedPtr<Rml::Decorator> ImageDecoratorInstancer::InstanceDecorator(const Rml::String&,
        const Rml::PropertyDictionary& properties,const Rml::DecoratorInstancerInterface& textures) {
    auto source=properties.GetProperty(source_)->Get<Rml::String>();
    if (properties.GetProperty(sampling_)->Get<int>()==1) source+=nearestImageSuffix;
    const auto texture=textures.GetTexture(source);
    if (!texture) return {};
    return Rml::MakeShared<ImageDecorator>(texture,Mode(properties.GetProperty(mode_)->Get<int>()),
        readRect(properties.GetProperty(region_)->Get<Rml::String>()),
        readRect(properties.GetProperty(slices_)->Get<Rml::String>()));
}

}
