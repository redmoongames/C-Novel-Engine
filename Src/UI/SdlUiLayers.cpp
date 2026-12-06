#include "UI/SdlUiLayers.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace cn {
namespace {

using Pixel=std::array<std::uint8_t,4>;
using Pixels=std::vector<Pixel>;

void boxBlur(const Pixels& input,Pixels& output,int width,int height,int radius,bool vertical) {
    const int lines=vertical?width:height, length=vertical?height:width;
    const int divisor=radius*2+1;
    const auto offset=[&](int line,int i) {
        return vertical?std::size_t(i)*width+line:std::size_t(line)*width+i;
    };
    for (int line=0;line<lines;++line) {
        std::array<int,4> sum{};
        const auto add=[&](int i,int sign) {
            const auto& pixel=input[offset(line,std::clamp(i,0,length-1))];
            for (int channel=0;channel<4;++channel) sum[channel]+=sign*pixel[channel];
        };
        for (int i=-radius;i<=radius;++i) add(i,1);
        for (int i=0;i<length;++i) {
            auto& out=output[offset(line,i)];
            for (int channel=0;channel<4;++channel) out[channel]=std::uint8_t((sum[channel]+divisor/2)/divisor);
            add(i-radius,-1);
            add(i+radius+1,1);
        }
    }
}

void blur(Pixels& pixels,int width,int height,float sigma) {
    if (sigma<.5f) return;
    Pixels scratch(pixels.size());
    // Three separable box passes approximate a Gaussian at constant work per pixel.
    const auto radius=std::max(1,int(std::round(sigma-.5f)));
    for (int i=0;i<3;++i) {
        boxBlur(pixels,scratch,width,height,radius,false);
        boxBlur(scratch,pixels,width,height,radius,true);
    }
}

float edge(SDL_FPoint a,SDL_FPoint b,float x,float y) {
    return (b.x-a.x)*(y-a.y)-(b.y-a.y)*(x-a.x);
}

bool contains(const std::array<SDL_FPoint,3>& triangle,float x,float y) {
    const auto a=edge(triangle[0],triangle[1],x,y);
    const auto b=edge(triangle[1],triangle[2],x,y);
    const auto c=edge(triangle[2],triangle[0],x,y);
    return (a>=0 && b>=0 && c>=0) || (a<=0 && b<=0 && c<=0);
}

}

SdlUiLayers::SdlUiLayers(SDL_Renderer* renderer):renderer_(renderer) {}

void SdlUiLayers::begin() {
    base_=SDL_GetRenderTarget(renderer_);
    SDL_Rect area{};
    SDL_GetCurrentRenderOutputSize(renderer_,&area.w,&area.h);
    if (area.w!=area_.w || area.h!=area_.h) pool_.clear();
    area_=area;
    masks_.clear();
    maskEnabled_=false;
}

void SdlUiLayers::scissor(const SDL_Rect* rectangle) {
    clipped_=rectangle!=nullptr;
    if (rectangle) clip_=*rectangle;
    SDL_SetRenderClipRect(renderer_,rectangle);
}

void SdlUiLayers::maskEnabled(bool enabled) { maskEnabled_=enabled; }

void SdlUiLayers::mask(Rml::ClipMaskOperation operation,const std::vector<SDL_Vertex>& vertices,
                       const std::vector<int>& indices) {
    if (operation!=Rml::ClipMaskOperation::Intersect) masks_.clear();
    auto& mask=masks_.emplace_back(Mask{operation,{}});
    mask.triangles.reserve(indices.size()/3);
    for (std::size_t i=0;i+2<indices.size();i+=3) {
        const Triangle triangle{vertices[indices[i]].position,vertices[indices[i+1]].position,vertices[indices[i+2]].position};
        if (edge(triangle[0],triangle[1],triangle[2].x,triangle[2].y)!=0)
            mask.triangles.push_back(triangle);
    }
}

bool SdlUiLayers::masked(float x,float y) const {
    for (const auto& mask : masks_) {
        const auto inside=std::ranges::any_of(mask.triangles,[&](const Triangle& triangle){ return contains(triangle,x,y); });
        if (inside==(mask.operation==Rml::ClipMaskOperation::SetInverse)) return true;
    }
    return false;
}

SDL_Texture* SdlUiLayers::target(Rml::LayerHandle layer) const { return layer?pool_[layer-1].get():base_; }
bool SdlUiLayers::canDraw() const { return !depth_ || target(depth_); }

bool SdlUiLayers::select(Rml::LayerHandle layer) {
    auto* texture=target(layer);
    if (layer && !texture) return false;
    if (SDL_GetRenderTarget(renderer_)!=texture && !SDL_SetRenderTarget(renderer_,texture)) return false;
    SDL_SetRenderClipRect(renderer_,clipped_?&clip_:nullptr);
    return true;
}

Rml::LayerHandle SdlUiLayers::push() {
    if (depth_==pool_.size())
        pool_.emplace_back(SDL_CreateTexture(renderer_,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_TARGET,area_.w,area_.h),
                           SDL_DestroyTexture);
    ++depth_;
    if (select(depth_)) {
        // Clear all channels, including alpha, so filtered transparent content composes correctly.
        Uint8 r=0,g=0,b=0,a=0;
        SDL_GetRenderDrawColor(renderer_,&r,&g,&b,&a);
        SDL_SetRenderDrawColor(renderer_,0,0,0,0);
        SDL_RenderClear(renderer_);
        SDL_SetRenderDrawColor(renderer_,r,g,b,a);
    }
    return depth_;
}

void SdlUiLayers::pop() {
    --depth_;
    select(depth_);
}

void SdlUiLayers::composite(Rml::LayerHandle source,Rml::LayerHandle destination,Rml::BlendMode blend,
                            Rml::Span<const Rml::CompiledFilterHandle> filters) {
    auto region=area_;
    if (clipped_ && !SDL_GetRectIntersection(&area_,&clip_,&region)) return;
    if (region.w<=0 || region.h<=0) return;
    if ((source && !target(source)) || (destination && !target(destination))) return;
    const SDL_FRect bounds{float(region.x),float(region.y),float(region.w),float(region.h)};
    const bool replace=blend==Rml::BlendMode::Replace;
    const bool hasMask=maskEnabled_ && !masks_.empty();
    auto* texture=target(source);
    if (source!=destination && texture && filters.empty() && !hasMask &&
        SDL_SetTextureBlendMode(texture,replace?SDL_BLENDMODE_NONE:SDL_BLENDMODE_BLEND_PREMULTIPLIED)) {
        if (select(destination)) SDL_RenderTexture(renderer_,texture,&bounds,&bounds);
        select(depth_);
        return;
    }
    if (!select(source)) return;
    using Surface=std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)>;
    const Surface captured(SDL_RenderReadPixels(renderer_,&region),SDL_DestroySurface);
    select(depth_);
    if (!captured || captured->w!=region.w || captured->h!=region.h) return;
    const Surface converted(SDL_ConvertSurface(captured.get(),SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface);
    if (!converted) return;
    Pixels pixels(std::size_t(region.w)*region.h);
    for (int y=0;y<region.h;++y)
        std::memcpy(&pixels[std::size_t(y)*region.w],static_cast<const std::uint8_t*>(converted->pixels)+y*converted->pitch,
                    std::size_t(region.w)*sizeof(Pixel));
    for (const auto filter : filters) blur(pixels,region.w,region.h,*reinterpret_cast<const float*>(filter));
    if (hasMask) {
        for (int y=0;y<region.h;++y)
            for (int x=0;x<region.w;++x)
                if (masked(region.x+x+.5f,region.y+y+.5f)) pixels[std::size_t(y)*region.w+x]={};
    }
    if (!replace) {
        // SDL stores premultiplied layers, while the portable upload path uses standard alpha blending.
        for (auto& pixel : pixels) if (const auto alpha=pixel[3]; alpha && alpha!=255)
            for (int i=0;i<3;++i) pixel[i]=std::uint8_t(std::min(255,(pixel[i]*255+alpha/2)/alpha));
    }
    float uploadWidth=0,uploadHeight=0;
    if (upload_) SDL_GetTextureSize(upload_.get(),&uploadWidth,&uploadHeight);
    if (uploadWidth<region.w || uploadHeight<region.h)
        upload_.reset(SDL_CreateTexture(renderer_,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,
            std::max(int(uploadWidth),region.w),std::max(int(uploadHeight),region.h)));
    const SDL_Rect subrect{0,0,region.w,region.h};
    const SDL_FRect from{0,0,float(region.w),float(region.h)};
    if (!upload_ || !SDL_UpdateTexture(upload_.get(),&subrect,pixels.data(),region.w*int(sizeof(Pixel)))) return;
    SDL_SetTextureBlendMode(upload_.get(),replace?SDL_BLENDMODE_NONE:SDL_BLENDMODE_BLEND);
    if (select(destination)) SDL_RenderTexture(renderer_,upload_.get(),&from,&bounds);
    select(depth_);
}

}
