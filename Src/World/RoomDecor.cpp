#include "World/Rooms.hpp"

#include "World/Map2D.hpp"
#include "stb_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace cn {
namespace {
using Ink=std::array<std::uint8_t,4>;
const Json empty=Json::object();

const Json& section(const Json& value,std::string_view key) {
    const auto it=value.find(key);
    return it==value.end()?empty:*it;
}

int wrap(int value,int mod) { return (value%mod+mod)%mod; }
int phase(int value) { return wrap(value,3); }
std::uint8_t byte(float value) { return std::uint8_t(std::clamp(std::lround(value),0l,255l)); }

struct Image {
    int width=0, height=0;
    std::vector<std::uint8_t> pixels;
    Ink at(int x,int y) const {
        const auto p=(std::size_t(wrap(y,height))*width+wrap(x,width))*4;
        return {pixels[p],pixels[p+1],pixels[p+2],pixels[p+3]};
    }
};

Image loadImage(const fs::path& path) {
    const auto bytes=readText(path);
    Image result;
    const std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> rgba(
        stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),int(bytes.size()),
                              &result.width,&result.height,nullptr,4),stbi_image_free);
    if (!rgba) throw std::runtime_error("Cannot decode room decor: "+path.string());
    result.pixels.assign(rgba.get(),rgba.get()+std::size_t(result.width)*result.height*4);
    return result;
}

struct Decor {
    Map2D& map;
    const RoomKit& kit;
    const Json& layout;
    RoomWorld& room;
    int size, scale;
    std::string grid;
    std::shared_ptr<RoomRaster> output;
    std::map<std::string,Image,std::less<>> images;
    bool painted=false;

    Decor(Map2D& world,const RoomKit& assets,const Json& data)
        : map(world),kit(assets),layout(data),room(*map.room),size(map.tileWidth),scale(size/16),grid(std::to_string(size)),
          output(std::make_shared<RoomRaster>(RoomRaster{map.columns*size,map.rows*size,{}})) {
        output->pixels.resize(std::size_t(output->width)*output->height*4);
    }

    const Image& image(const std::string& path) {
        if (const auto found=images.find(path);found!=images.end()) return found->second;
        return images.emplace(path,loadImage(kit.file(path))).first->second;
    }

    void put(int x,int y,Ink ink) {
        if (!ink[3] || x<0 || y<0 || x>=output->width || y>=output->height) return;
        painted=true;
        const auto p=(std::size_t(y)*output->width+x)*4;
        auto* pixel=output->pixels.data()+p;
        if (ink[3]==255 || !pixel[3]) {
            std::copy(ink.begin(),ink.end(),pixel);
            return;
        }
        const float alpha=ink[3]/255.f, back=pixel[3]*(1-alpha);
        const float total=ink[3]+back;
        for (int c=0;c<3;++c) pixel[c]=byte((ink[c]*ink[3]+pixel[c]*back)/total);
        pixel[3]=byte(total);
    }

    int mapX(int x) const { return (x+roomSidePadding)*size; }
    int mapY(int y) const { return (y+roomTopPadding)*size; }

    std::optional<RoomCell> wallPixel(int x,int y) const {
        if (x<0 || y<0) return {};
        return room.wallAt(x/size,y/size,map.columns);
    }

    bool hasFacade(RoomCell base) const {
        return room.wallAt(base.x+roomSidePadding,base.y+roomTopPadding-1,map.columns)==base;
    }

    bool flag(const char* key,bool fallback) const {
        return section(layout,"decor").value(key,fallback);
    }

    void surfaces() {
        // A single terrain raster shares pixel boundaries even under SDL logical presentation.
        // Surface tiles remain available separately for editing, lighting and collision queries.
        for (const auto& layer:map.back) for (int y=0;y<layer.height;++y) for (int x=0;x<layer.width;++x) {
            const auto gid=layer.cells[y*layer.width+x];
            if (!gid) continue;
            const auto atlas=std::ranges::find_if(map.atlases,[&](const auto& entry) {
                return gid>=entry.first&&gid-entry.first<std::uint32_t(entry.count);
            });
            if (atlas==map.atlases.end()) continue;
            const auto& sheet=image(atlas->image.lexically_relative(kit.root).generic_string());
            const int tile=gid-atlas->first, left=(tile%atlas->columns)*size, top=(tile/atlas->columns)*size;
            for (int py=0;py<size;++py) for (int px=0;px<size;++px)
                put(x*size+px,y*size+py,sheet.at(left+px,top+py));
        }
    }

    float profile(RoomCell cell,const char* key,const char* kind) const {
        if (!room.plan.walkable(cell)) return 0.f;
        const auto& zone=room.plan.zones.at(std::string(room.plan.zone(cell)));
        const auto& surface=section(section(layout,"surfaces"),roomKey(cell));
        const auto& decor=section(layout,"decor");
        const auto enabled=decor.find(std::string(key)+"Enabled");
        if (enabled!=decor.end() && !enabled->get<bool>()) return 0.f;
        const auto& defaults=kit.data.at("defaults");
        const auto& selected=surface.contains(key)?surface.at(key):zone.contains(key)?zone.at(key):
            decor.contains(key)?decor.at(key):defaults.at(key);
        if (selected.is_null()) return enabled==decor.end()?0.f:1.f;
        const auto& profile=kit.data.at("trim").at(kind);
        if (selected==profile.at("id")) return 1.f;
        const auto& styles=section(profile,"styles");
        const auto id=selected.get<std::string>();
        if (!styles.contains(id)) throw std::runtime_error("Unknown room trim profile: "+id);
        return styles.at(id).value("brightness",1.f);
    }

    void shadows() {
        const auto& rule=kit.data.at("shadows");
        const auto& rgb=rule.at("color");
        const auto& dither=rule.at("dither");
        const int step=dither.at("alphaStep");
        const auto pixelAlpha=[&](int alpha,int x,int y) {
            const int threshold=dither.at("thresholds")[y&3][x&3];
            return std::clamp(int(std::floor((alpha+step-(threshold+.5f)*step/16)/step))*step,0,255);
        };
        const auto& topAlpha=rule.at("topAlpha");
        const auto& bottomAlpha=rule.at("wallTrimAlpha");
        const auto& grain=rule.at("topGrain");
        const auto& topOffset=rule.at("topOffset");
        const auto& bottomOffset=rule.at("wallTrimOffset");
        const bool shadowsEnabled=flag("shadows",true);
        const Ink baseColor{rgb[0],rgb[1],rgb[2],255};
        const auto shade=[&](int x,int y,int opacity) {
            if (opacity<=0) return;
            auto ink=baseColor;
            ink[3]=byte(opacity);
            for (int dy=0;dy<scale;++dy) for (int dx=0;dx<scale;++dx) put(x+dx,y+dy,ink);
        };
        for (const auto& face:room.faces) {
            const int x0=mapX(face.start.x),bottom=mapY(face.start.y),top=bottom-room.plan.wallHeight*size;
            const int width=face.length*16, height=room.plan.wallHeight*16;
            const bool narrow=face.length==1;
            const int reach=narrow?rule.at("narrow").at("topReach16").get<int>():rule.at("topReachCells").get<int>()*16;
            const int sideReach=std::min(width/2,narrow?rule.at("narrow").at("sideReach16").get<int>():rule.at("sideReachCells").get<int>()*16);
            const int sideOpacity=rule.at("sideOpacity");
            for (int x=0;x<width;++x) {
                const RoomCell base{face.start.x+x/16,face.start.y};
                const bool crown=profile(base,"ceilingTrim","ceiling");
                const bool lower=profile(base,"wallTrim","wall");
                const int start=crown?kit.data.at("trim").at("ceiling").at("height16").get<int>():0;
                const int lowerStart=height-kit.data.at("trim").at("wall").at("rise16").get<int>()-1;
                const int xx=x0+x*scale;
                for (int y=0;y<height;++y) {
                    const int yy=top+y*scale;
                    if (wallPixel(xx,yy)!=base) continue;
                    if (x==0 || x==width-1) shade(xx,yy,158);
                    if (!shadowsEnabled) continue;
                    const int fromTop=y-start;
                    if (fromTop>=0 && fromTop<reach) {
                        const int row=fromTop*int(topAlpha.size())/reach;
                        const int ripple=row<int(topOffset.size())?topOffset[row].get<int>():0;
                        const int column=face.start.x*16+x;
                        int alpha=topAlpha[row].get<int>()+(column&1?-ripple:ripple);
                        const int band=(row-8)%16;
                        if (row>=8 && band<int(grain.size())) alpha+=grain[band].get_ref<const std::string&>()[column%16]-'4';
                        shade(xx,yy,pixelAlpha(alpha,column,fromTop));
                    }
                    const int fromBottom=lowerStart-y;
                    if (lower && !narrow && fromBottom>=0 && fromBottom<int(bottomAlpha.size())) {
                        const int ripple=bottomOffset[fromBottom];
                        shade(xx,yy,bottomAlpha[fromBottom].get<int>()+(x&1?-ripple:ripple));
                    }
                    const int distance=std::min(x,width-1-x);
                    if (distance<sideReach) {
                        const float fade=1.f-float(distance)/sideReach;
                        const int alpha=std::max(1,int(std::lround(sideOpacity*fade*fade)));
                        shade(xx,yy,x<width/2?alpha:pixelAlpha(alpha,distance,y));
                    }
                }
            }
        }
    }

    void trim() {
        const auto& rule=kit.data.at("trim");
        const auto& atlas=image(rule.at("atlases").at(grid).at("image"));
        const auto index=readJson(kit.file(rule.at("index16").get<std::string>()));
        std::map<std::string,std::vector<const Json*>,std::less<>> pieces;
        for (const auto& piece:index.at("sprites")) {
            const auto id=piece.at("id").get<std::string>();
            pieces[id.substr(0,id.size()-3)].push_back(&piece);
        }
        const auto paint=[&](const std::string& id,RoomCell anchor,RoomCell owner,bool wallEnd=false) {
            const auto it=pieces.find(id);
            if (it==pieces.end()) return;
            for (const auto* piece:it->second) {
                const bool wall=piece->at("role")=="wall";
                const auto brightness=profile(owner,wall?"wallTrim":"floorTrim",wall?"wall":"floor");
                if (!brightness) continue;
                const auto& off=piece->at("offset");
                const auto& rect=piece->at("rect");
                const int x0=mapX(anchor.x+off[0].get<int>()), y0=mapY(anchor.y+off[1].get<int>());
                for (int y=0;y<size;++y) for (int x=0;x<size;++x) {
                    auto ink=atlas.at(rect[0].get<int>()*scale+x,rect[1].get<int>()*scale+y);
                    if (!ink[3] || x0+x<0 || y0+y<0) continue;
                    const auto pixel=room.atMapCell((x0+x)/size,(y0+y)/size);
                    const auto facade=wallPixel(x0+x,y0+y);
                    if (wall ? (!wallEnd&&(!facade||facade->y!=owner.y)) || (wallEnd&&facade&&facade->y>owner.y)
                             : !room.plan.walkable(pixel)||facade.has_value()) continue;
                    if (brightness!=1.f) for (int c=0;c<3;++c) ink[c]=byte(ink[c]*brightness);
                    put(x0+x,y0+y,ink);
                }
            }
        };
        const auto floor=[&](int x,int y){return room.plan.walkable({x,y});};
        std::set<RoomCell> southCorners;
        for (int y=0;y<room.plan.rows;++y) for (int x=0;x<room.plan.columns;++x) {
            if (!floor(x,y)) continue;
            if (!floor(x-1,y)) paint("edge-W-"+std::to_string(phase(y))+"-void",{x,y},{x,y});
            if (!floor(x+1,y)) paint("edge-E-"+std::to_string(phase(y))+"-void",{x+1,y},{x,y});
            if (!floor(x,y-1)) {
                const bool face=hasFacade({x,y});
                paint("edge-N-"+std::to_string(phase(x))+(face?"":"-flat"),{x,y},{x,y});
            }
            if (floor(x,y+1)||!floor(x-1,y+1)) continue;
            int end=x;
            while (floor(end,y)&&!floor(end,y+1)) ++end;
            if (!floor(end,y)||!floor(end,y+1)||!floor(x-1,y)) continue;
            southCorners.insert({x,y+1});
            southCorners.insert({end,y+1});
            for (int col=x;col<end;++col) paint("edge-S-"+std::to_string(phase(col)),{col,y+1},{col,y});
        }
        struct Quadrant { int x,y; const char* id; };
        constexpr std::array<Quadrant,4> quadrants{{{-1,-1,"NW"},{0,-1,"NE"},{0,0,"SE"},{-1,0,"SW"}}};
        for (int y=0;y<=room.plan.rows;++y) for (int x=0;x<=room.plan.columns;++x) {
            std::array<bool,4> filled{};
            for (int q=0;q<4;++q) filled[q]=floor(x+quadrants[q].x,y+quadrants[q].y);
            const auto count=std::count(filled.begin(),filled.end(),true);
            const bool concave=count==3;
            if (count!=1 && !concave && !(count==2 && filled[0]==filled[2])) continue;
            for (int i=0;i<4;++i) {
                if (filled[i]==concave) continue;
                const auto q=quadrants[i];
                const bool south=(q.y<0)!=concave;
                if (south && !southCorners.contains({x,y})) continue;
                const RoomCell contact{x+q.x,y};
                const bool face=!south&&hasFacade(contact);
                const RoomCell owner=concave?RoomCell{x+q.x,y+(south?-1:0)}:RoomCell{x+q.x,y+q.y};
                const auto id=std::string(concave?"concave-":"convex-")+q.id+"-"+std::to_string(phase(x))+"-"+
                    std::to_string(phase(y))+(face?"":"-flat")+(south?"":"-void");
                paint(id,{x,y},owner);
            }
        }
        for (const auto& run:room.faces) {
            const int x=run.start.x,y=run.start.y,end=x+run.length;
            if (floor(x-1,y-1)) paint("wall-end-W-"+std::to_string(phase(x)),{x,y},{x,y},true);
            if (floor(end,y-1)) paint("wall-end-E-"+std::to_string(phase(end)),{end,y},{end-1,y},true);
        }
    }

    void ceiling() {
        const auto& pieces=kit.data.at("trim").at("ceiling").at("pieces");
        const auto crown=[&](RoomCell cell){return hasFacade(cell)&&profile(cell,"ceilingTrim","ceiling");};
        for (const auto& face:room.faces) for (int x=face.start.x;x<face.start.x+face.length;++x) {
            const int y=face.start.y;
            if (!crown({x,y})) continue;
            const bool left=crown({x-1,y}),right=crown({x+1,y});
            const auto& candidates=pieces.at(left ? (right?"straight":"right-end") : (right?"left-end":"both-ends"));
            const auto& piece=*std::ranges::find_if(candidates,[&](const auto& value){return value.at("phase")==phase(x);});
            const auto& tile=image(piece.at("variants").at(grid));
            const int startX=mapX(x)+piece.at("offset16")[0].get<int>()*scale;
            const int startY=mapY(y-room.plan.wallHeight);
            const auto brightness=profile({x,y},"ceilingTrim","ceiling");
            for (int py=0;py<tile.height;++py) for (int px=0;px<tile.width;++px) {
                const auto wall=wallPixel(startX+px,startY+py);
                if (wall&&wall->y>y) continue;
                auto ink=tile.at(px,py);
                if (brightness!=1.f) for (int c=0;c<3;++c) ink[c]=byte(ink[c]*brightness);
                put(startX+px,startY+py,ink);
            }
        }
    }

    void frame() {
        const auto& rule=kit.data.at("frame");
        const int beam=rule.at("width16").get<int>()*scale, lip=rule.at("sideOverhang16").get<int>()*scale;
        const float shade=rule.at("shade");
        const int extent=rule.at("textureSheetSampleScale");
        const auto& sheets=rule.at("textureSheets");
        const auto& n=image(sheets.at("north")), &e=image(sheets.at("east"));
        const auto& s=image(sheets.at("south")), &w=image(sheets.at("west"));
        const auto occupied=[&](int x,int y) {
            const auto cell=room.atMapCell(x,y);
            return room.wallAt(x,y,map.columns).has_value()||room.plan.walkable(cell)||room.plan.masonry.contains(cell);
        };
        const auto ink=[&](int side,int x,int y,int d,float miter=1.f){
            const int depth=(beam-1-std::max(0,d))*extent/scale;
            const int u=(x-mapX(0))*extent/scale, v=(y-mapY(0))*extent/scale;
            Ink color;
            if (side==0) color=n.at(u,depth);
            else if (side==1) color=e.at(int(std::lround(depth*.72)),v);
            else if (side==2) color=s.at(u,int(depth*.72));
            else color=w.at(int(std::lround(depth*.72)),v);
            for (int c=0;c<3;++c) color[c]=byte(color[c]*shade*miter);
            return color;
        };
        constexpr std::array<RoomCell,4> directions{{{0,-1},{1,0},{0,1},{-1,0}}};
        for (int y=0;y<map.rows;++y) for (int x=0;x<map.columns;++x) {
            if (!occupied(x,y)) continue;
            for (int side=0;side<4;++side) {
                const auto dir=directions[side];
                if (occupied(x+dir.x,y+dir.y)) continue;
                for (int t=0;t<size;++t) for (int d=side%2?-lip:0;d<beam;++d) {
                    const int xx=x*size+(side==1?size+d:side==3?-1-d:t);
                    const int yy=y*size+(side==2?size+d:side==0?-1-d:t);
                    put(xx,yy,ink(side,xx,yy,d));
                }
            }
        }
        for (int y=1;y<map.rows;++y) for (int x=1;x<map.columns;++x) {
            const std::array<bool,4> cells{occupied(x-1,y-1),occupied(x,y-1),occupied(x,y),occupied(x-1,y)};
            const int count=std::count(cells.begin(),cells.end(),true);
            const bool inside=count==3;
            if (count!=1&&!inside&&!(count==2&&cells[0]==cells[2])) continue;
            for (int q=0;q<4;++q) {
                if (cells[q]==inside) continue;
                const bool left=(q==0||q==3)!=inside, up=(q<2)!=inside;
                const int v=left?1:3,h=up?2:0;
                for (int dy=0;dy<beam;++dy) for (int dx=0;dx<beam;++dx) {
                    const int xx=x*size+(left?dx:-1-dx), yy=y*size+(up?dy:-1-dy);
                    const bool vertical=inside?dx>dy:dx<dy;
                    put(xx,yy,ink(vertical?v:h,xx,yy,vertical?dx:dy,std::abs(dx-dy)<scale?.82f:1.f));
                }
            }
        }
    }
};
}

void decorateRoomMap(Map2D& map,const RoomKit& kit,const Json& layout) {
    Decor decor(map,kit,layout);
    const bool frame=decor.flag("frame",kit.data.at("defaults").value("frameEnabled",true));
    decor.surfaces();
    decor.shadows();
    decor.trim();
    decor.ceiling();
    if (frame) decor.frame();
    if (decor.painted) map.room->decor=std::move(decor.output);
}
}
