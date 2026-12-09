#include "Core/Rooms.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <stdexcept>

namespace cn {
namespace {
int integer(const Json& value,int low,int high,const char* label) {
    if (!value.is_number_integer() || value<low || value>high)
        throw std::runtime_error(std::string("Invalid room ")+label);
    return value.get<int>();
}

std::array<int,2> pngSize(const fs::path& path) {
    std::array<unsigned char,24> header{};
    std::ifstream input(path,std::ios::binary);
    constexpr std::array<unsigned char,8> signature{137,80,78,71,13,10,26,10};
    if (!input.read(reinterpret_cast<char*>(header.data()),header.size()) ||
        !std::equal(signature.begin(),signature.end(),header.begin()) ||
        !std::equal(header.begin()+12,header.begin()+16,"IHDR"))
        throw std::runtime_error("Invalid room PNG: "+path.string());
    const auto read=[&](int i) {
        const auto size=unsigned(header[i])<<24 | unsigned(header[i+1])<<16 |
                        unsigned(header[i+2])<<8 | unsigned(header[i+3]);
        if (!size || size>16384) throw std::runtime_error("Invalid room PNG dimensions: "+path.string());
        return int(size);
    };
    return {read(16),read(20)};
}

void checkRect(const Json& rect, int width, int height) {
    if (!rect.is_array() || rect.size()!=4) throw std::runtime_error("Room atlas rectangle must have four fields");
    const auto x=integer(rect[0],0,width-1,"atlas x"), y=integer(rect[1],0,height-1,"atlas y");
    integer(rect[2],1,width-x,"atlas width");
    integer(rect[3],1,height-y,"atlas height");
}

void checkPair(const Json& data, int low, int high,const char* label) {
    if (!data.is_array() || data.size()!=2) throw std::runtime_error(std::string("Invalid room ")+label);
    for (const auto& value:data) integer(value,low,high,label);
}
}

bool RoomPlan::contains(RoomCell cell) const {
    return cell.x>=0 && cell.y>=0 && cell.x<columns && cell.y<rows;
}

std::string_view RoomPlan::zone(RoomCell cell) const {
    if (!contains(cell)) return {};
    return floor[cell.y*columns+cell.x];
}

std::string roomKey(RoomCell cell) { return std::to_string(cell.x)+","+std::to_string(cell.y); }

Json newRoomPlan(int cellSize,int wallHeight,int columns,int rows,int clearanceAboveWall) {
    if (cellSize!=16 && cellSize!=32) throw std::runtime_error("Room grid must be 16 or 32 px");
    if (wallHeight<1 || wallHeight>maxRoomWallHeight || clearanceAboveWall<0 ||
        clearanceAboveWall>roomTopPadding-wallHeight ||
        columns<1 || rows<1 || columns>roomPlanLimit || rows>roomPlanLimit)
        throw std::runtime_error("Invalid room plan dimensions");
    return {{"schema",1},{"cellSize",cellSize},{"wallHeight",wallHeight},{"clearanceAboveWall",clearanceAboveWall},
        {"columns",columns},{"rows",rows},
        {"floor",std::vector<std::string>(columns*rows)},{"zones",{{"room",{{"name","Комната"}}}}}};
}

RoomPlan readRoomPlan(const Json& data) {
    if (data.value("schema",0)!=1) throw std::runtime_error("Unsupported room plan schema");
    RoomPlan plan{integer(data.at("columns"),1,roomPlanLimit,"columns"),integer(data.at("rows"),1,roomPlanLimit,"rows"),
        integer(data.at("cellSize"),16,32,"grid"),integer(data.at("wallHeight"),1,maxRoomWallHeight,"wall height"),
        integer(data.value("clearanceAboveWall",Json(defaultRoomClearance)),0,roomTopPadding-1,"clearance above wall")};
    if (plan.requiredClearance()>roomTopPadding) throw std::runtime_error("Wall and clearance exceed the room plan margin");
    if (plan.cellSize!=16 && plan.cellSize!=32) throw std::runtime_error("Room grid must be 16 or 32 px");
    if (!data.at("zones").is_object() || data.at("zones").empty()) throw std::runtime_error("Room plan requires zones");
    for (const auto& [id,zone]:data.at("zones").items()) {
        if (id.empty() || !zone.is_object() || zone.value("name",std::string{}).empty())
            throw std::runtime_error("Invalid room zone");
        plan.zones.emplace(id,zone);
    }
    plan.floor=data.at("floor").get<std::vector<std::string>>();
    if (plan.floor.size()!=std::size_t(plan.columns)*plan.rows) throw std::runtime_error("Room floor dimensions disagree");
    for (const auto& id:plan.floor)
        if (!id.empty() && !plan.zones.contains(id)) throw std::runtime_error("Unknown room zone: "+id);
    const auto coordinates=[&](const char* key) {
        std::set<RoomCell> result;
        const auto cells=data.value(key,Json::array());
        if (!cells.is_array()) throw std::runtime_error(std::string("Invalid room ")+key);
        for (const auto& cell:cells) {
            if (!cell.is_array() || cell.size()!=2) throw std::runtime_error(std::string("Invalid room ")+key);
            result.insert({integer(cell[0],0,plan.columns-1,"cell x"),integer(cell[1],0,plan.rows-1,"cell y")});
        }
        return result;
    };
    plan.openings=coordinates("openings");
    plan.masonry=coordinates("masonry");
    for (const auto cell:plan.masonry)
        if (plan.walkable(cell)) throw std::runtime_error("A room cell cannot be floor and masonry");
    for (const auto* key:{"surfaces","floorTiles","wallTiles","decor"})
        if (data.contains(key) && !data.at(key).is_object()) throw std::runtime_error(std::string("Invalid room ")+key);
    return plan;
}

std::vector<RoomConflict> roomConflicts(const RoomPlan& plan) {
    std::vector<RoomConflict> result;
    for (int x=0;x<plan.columns;++x) {
        int upper=-1;
        for (int y=0;y<plan.rows;++y) {
            if (!plan.walkable({x,y})) continue;
            const int gap=y-upper-1;
            if (gap>0 && !plan.openings.contains({x,y})) {
                if (upper>=0 && gap<plan.requiredClearance()) result.push_back({{x,y},gap});
                else for (int row=y-plan.requiredClearance();row<y-plan.wallHeight;++row) {
                    if (!plan.masonry.contains({x,row})) continue;
                    result.push_back({{x,y},gap,RoomCell{x,row}});
                    break;
                }
            }
            upper=y;
        }
    }
    return result;
}

std::vector<RoomFace> roomFaces(const RoomPlan& plan,const std::vector<RoomConflict>& conflicts) {
    std::set<RoomCell> blocked;
    for (const auto& conflict:conflicts) blocked.insert(conflict.lower);
    const auto facade=[&](RoomCell cell) {
        return plan.walkable(cell) && !plan.walkable({cell.x,cell.y-1}) &&
            !plan.openings.contains(cell) && !blocked.contains(cell);
    };
    std::vector<RoomFace> result;
    for (int y=0;y<plan.rows;++y) for (int x=0;x<plan.columns;) {
        if (!facade({x,y})) { ++x; continue; }
        const int start=x;
        const auto zone=plan.zone({x,y});
        do { ++x; } while (facade({x,y}) && plan.zone({x,y})==zone);
        result.push_back({{start,y},x-start});
    }
    return result;
}

fs::path RoomKit::file(std::string_view relative) const {
    const auto path=fs::path(std::string(relative));
    if (path.empty() || path.is_absolute() || !containsPath(root,root/path))
        throw std::runtime_error("Room kit reference leaves the kit: "+std::string(relative));
    const auto result=(root/path).lexically_normal();
    if (!fs::is_regular_file(result)) throw std::runtime_error("Missing room kit resource: "+result.string());
    return result;
}

RoomKit readRoomKit(const Project& project,const std::string& asset) {
    const auto path=project.asset(asset);
    RoomKit kit{path.parent_path(),readJson(path)};
    const auto& data=kit.data;
    if (data.value("schema",0)!=1 || data.value("referenceCellPx",0)!=16 || data.value("id",std::string{}).empty())
        throw std::runtime_error("Unsupported room kit schema: "+asset);
    std::set<int> sizes;
    for (const auto& entry:data.at("cellSizes")) {
        const auto size=integer(entry,16,32,"kit grid");
        if ((size!=16 && size!=32) || !sizes.insert(size).second) throw std::runtime_error("Invalid room kit grids");
    }
    if (!sizes.contains(16)) throw std::runtime_error("Room kit requires a 16 px reference grid");
    const auto atlases=[&](const Json& variants) {
        for (const int size:sizes) {
            const auto& variant=variants.at(std::to_string(size));
            const auto name=variant.at("tileset").get<std::string>();
            const auto definition=kit.file(name);
            const auto image=kit.file(variant.at("image").get<std::string>());
            const auto tiles=readJson(definition);
            const auto [width,height]=pngSize(image);
            const int columns=integer(tiles.at("columns"),1,1024,"atlas columns");
            const int count=integer(tiles.at("tilecount"),1,1048576,"atlas tile count");
            const auto imageRef=fs::path(tiles.at("image").get<std::string>());
            if (imageRef.is_absolute() || (definition.parent_path()/imageRef).lexically_normal()!=image ||
                tiles.at("tilewidth")!=size || tiles.at("tileheight")!=size || tiles.at("imagewidth")!=width ||
                tiles.at("imageheight")!=height || width!=columns*size || height%size ||
                count!=columns*(height/size) || tiles.value("margin",0)!=0 || tiles.value("spacing",0)!=0)
                throw std::runtime_error("Invalid room tileset grid: "+name);
            kit.atlases.emplace(name,RoomAtlas{definition,image,columns,height/size,size,count});
        }
    };
    const auto& floors=data.at("floors");
    if (!floors.is_object() || floors.empty()) throw std::runtime_error("Room kit has no floor materials");
    for (const auto& [id,floor]:floors.items()) {
        if (id.empty()) throw std::runtime_error("Room floor material ID is empty");
        atlases(floor.at("variants"));
        checkPair(floor.at("repeatCells"),1,64,"floor pattern size");
        for (const auto size:sizes) {
            const auto& variant=floor.at("variants").at(std::to_string(size));
            const auto& atlas=kit.atlases.at(variant.at("tileset").get<std::string>());
            if (floor.at("repeatCells")[0]>atlas.columns || floor.at("repeatCells")[1]>atlas.rows)
                throw std::runtime_error("Room floor pattern leaves its atlas: "+id);
        }
    }
    const auto& walls=data.at("walls");
    atlases(walls.at("variants"));
    atlases(walls.at("masonry"));
    const auto& wallAtlas=kit.atlases.at(walls.at("variants").at("16").at("tileset").get<std::string>());
    std::set<std::string> wallIds;
    for (const auto& stamp:walls.at("stamps")) {
        const auto id=stamp.at("id").get<std::string>();
        if (id.empty() || !wallIds.insert(id).second) throw std::runtime_error("Duplicate or empty wall material ID");
        const auto& rect=stamp.at("atlasRect16");
        checkRect(rect,wallAtlas.columns*16,wallAtlas.rows*16);
        for (const auto& value:rect)
            if (value.get<int>()%16) throw std::runtime_error("Wall stamp must be aligned to the room grid");
        if (stamp.contains("bands16")) {
            int height=0;
            for (const auto* key:{"top","middle","bottom"}) {
                const int band=integer(stamp.at("bands16").at(key),16,1024,"wall band");
                if (band%16) throw std::runtime_error("Wall band must be aligned to the room grid");
                height+=band;
            }
            if (height!=rect[3]) throw std::runtime_error("Wall bands do not fill their stamp");
        }
    }
    const auto& defaults=data.at("defaults");
    if (!floors.contains(defaults.at("floor").get<std::string>()) || !wallIds.contains(defaults.at("wall").get<std::string>()))
        throw std::runtime_error("Unknown default room material");
    const auto& trim=data.at("trim");
    atlases(trim.at("atlases"));
    const auto trimIndex=readJson(kit.file(trim.at("index16").get<std::string>()));
    const auto& trimAtlas=kit.atlases.at(trim.at("atlases").at("16").at("tileset").get<std::string>());
    std::set<std::string> trimIds;
    for (const auto& sprite:trimIndex.at("sprites")) {
        if (!trimIds.insert(sprite.at("id").get<std::string>()).second) throw std::runtime_error("Duplicate room trim piece");
        const auto& rect=sprite.at("rect");
        checkRect(rect,trimAtlas.columns*16,trimAtlas.rows*16);
        if (rect[0].get<int>()%16 || rect[1].get<int>()%16 || rect[2]!=16 || rect[3]!=16)
            throw std::runtime_error("Room trim piece must occupy one atlas cell");
        checkPair(sprite.at("offset"),-1,1,"trim anchor");
        const auto role=sprite.at("role").get<std::string>();
        if (role!="floor" && role!="wall") throw std::runtime_error("Invalid room trim layer");
    }
    for (const auto* role:{"floor","wall","ceiling"}) {
        const auto& profile=trim.at(role);
        if (profile.at("id").get<std::string>().empty()) throw std::runtime_error("Room trim requires an ID");
        const auto styles=profile.value("styles",Json::object());
        if (!styles.is_object()) throw std::runtime_error("Invalid trim styles");
        for (const auto& [id,style]:styles.items()) {
            const auto brightness=style.value("brightness",1.f);
            if (id.empty() || id==profile.at("id") || style.value("name",std::string{}).empty() ||
                !(brightness>=.1f && brightness<=2.f)) throw std::runtime_error("Invalid trim style");
        }
    }
    for (const auto* role:{"straight","left-end","right-end","both-ends"}) {
        const auto& pieces=trim.at("ceiling").at("pieces").at(role);
        std::set<int> phases;
        for (const auto& piece:pieces) {
            if (!phases.insert(integer(piece.at("phase"),0,2,"ceiling phase")).second)
                throw std::runtime_error("Duplicate ceiling phase");
            checkPair(piece.at("offset16"),-16,16,"ceiling anchor");
            for (const int size:sizes) pngSize(kit.file(piece.at("variants").at(std::to_string(size)).get<std::string>()));
        }
        if (phases.size()!=3) throw std::runtime_error("Incomplete ceiling trim profile");
    }
    for (const auto* side:{"north","east","south","west"})
        pngSize(kit.file(data.at("frame").at("textureSheets").at(side).get<std::string>()));
    std::set<std::string> furniture,styleIds;
    for (const auto& type:data.at("furniture")) {
        if (!furniture.insert(type.at("id").get<std::string>()).second) throw std::runtime_error("Duplicate furniture type");
        checkPair(type.at("footprint"),1,roomPlanLimit,"furniture footprint");
        for (const auto& style:type.at("variants")) {
            if (!styleIds.insert(style.at("id").get<std::string>()).second)
                throw std::runtime_error("Duplicate furniture style");
            for (const int size:sizes) {
                const auto& entry=style.at(std::to_string(size));
                const auto image=kit.file(entry.at("image").get<std::string>());
                const auto [width,height]=pngSize(image);
                const auto definition=readJson(kit.file(entry.at("definition").get<std::string>()));
                const auto& view=definition.at("views").at(definition.value("defaultView",std::string{"front"}));
                const auto actual=project.asset(view.at("image").get<std::string>()).lexically_normal();
                if (definition.value("schema",0)!=1 || definition.at("footprint")!=type.at("footprint") ||
                    actual!=image || view.at("width")!=width || view.at("height")!=height)
                    throw std::runtime_error("Invalid room furniture definition");
                checkPair(view.at("offset"),-4096,4096,"furniture anchor");
            }
        }
    }
    return kit;
}

}
