#include "Core/ObjectMetadata.hpp"

#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace cn {
namespace {

void requireLabel(const std::string& value) {
    if (value.empty() || value.find_first_not_of(" \t\r\n")==std::string::npos ||
        value.find_first_of("\t\r\n")!=std::string::npos) throw std::runtime_error("Invalid tag or layer name");
}

void collectTagged(const Json& nodes, std::string_view tag, std::vector<const Json*>& result) {
    for (const auto& node : nodes) {
        if (!node.value("enabled",true)) continue;
        if (objectTag(node)==tag) result.push_back(&node);
        if (node.contains("children")) collectTagged(node.at("children"),tag,result);
    }
}

}

ObjectMetadata objectMetadata(const Json& manifest) {
    ObjectMetadata result{{"Untagged","Respawn","Finish","MainCamera","Player","GameController"},
                          {"Default","TransparentFX","Ignore Raycast","","Water","UI"}};
    const auto tags=manifest.value("tags",Json::array());
    if (!tags.is_array()) throw std::runtime_error("tags must be an array");
    for (const auto& item : tags) {
        auto label=item.get<std::string>();
        requireLabel(label);
        if (std::find(result.tags.begin(),result.tags.end(),label)!=result.tags.end())
            throw std::runtime_error("Duplicate tag: "+label);
        result.tags.push_back(std::move(label));
    }
    const auto layers=manifest.value("layers",Json::object());
    if (!layers.is_object()) throw std::runtime_error("layers must map slot numbers to names");
    for (const auto& [key,value] : layers.items()) {
        int slot=0;
        const auto end=key.data()+key.size();
        const auto parsed=std::from_chars(key.data(),end,slot);
        if (parsed.ec!=std::errc{} || parsed.ptr!=end || slot<firstUserLayer || slot>=layerCount ||
            key!=std::to_string(slot)) throw std::runtime_error("Invalid user layer slot: "+key);
        auto label=value.get<std::string>();
        requireLabel(label);
        if (std::find(result.layers.begin(),result.layers.end(),label)!=result.layers.end())
            throw std::runtime_error("Duplicate layer name: "+label);
        result.layers[slot]=std::move(label);
    }
    return result;
}

std::string objectTag(const Json& object) { return object.value("tag",std::string("Untagged")); }

int objectLayer(const Json& object) {
    if (!object.contains("layer")) return 0;
    const auto& value=object.at("layer");
    if (!value.is_number_integer() || value<0 || value>=layerCount)
        throw std::runtime_error("Object layer must be an integer from 0 to 31");
    return value.get<int>();
}

LayerMask layerBit(int layer) {
    return layer>=0 && layer<layerCount ? LayerMask{1}<<layer : 0;
}

LayerMask readLayerMask(const Json& node, const char* key) {
    if (!node.contains(key)) return allLayers;
    const auto& value=node.at(key);
    if (!value.is_number_integer() || value<0 || value>allLayers)
        throw std::runtime_error("Invalid 32-bit layer mask");
    return value.get<LayerMask>();
}

std::vector<const Json*> findObjectsWithTag(const Json& nodes, std::string_view tag) {
    std::vector<const Json*> result;
    collectTagged(nodes,tag,result);
    return result;
}

}
