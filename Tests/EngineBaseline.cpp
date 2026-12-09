#include "Studio/SceneEditing.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using cn::Json;
using Clock = std::chrono::steady_clock;
constexpr int repetitions = 9;
constexpr int tilesPerStroke = 8;
constexpr char layerId[] = "floor";

int parseCount(std::string_view input, int min, int max) {
    int number = 0;
    const auto end = input.data() + input.size();
    const auto result = std::from_chars(input.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end || number < min || number > max)
        throw std::runtime_error("Baseline count outside the supported range: " + std::string(input));
    return number;
}

template <typename Operation>
double milliseconds(Operation operation) {
    const auto start = Clock::now();
    operation();
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

Json summary(std::vector<double> samples) {
    if (samples.empty()) return nullptr;
    std::ranges::sort(samples);
    return {{"samples", samples.size()}, {"medianMs", samples[samples.size() / 2]}, {"maxMs", samples.back()}};
}

Json makeScene(int side) {
    auto layer = cn::studio::makeTileLayer(layerId, "floor");
    auto& cells = layer.at("children").get_ref<Json::array_t&>();
    cells.reserve(side * side);
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const auto position = std::to_string(x) + "," + std::to_string(y);
            cells.push_back({{"id", "floor/" + position}, {"name", "Tile " + position}, {"type", "Object"},
                             {"tile", {{"x", x}, {"y", y}, {"gid", 1}}}});
        }
    }
    Json map = {{"id", "baseline-map"}, {"name", "Baseline map"}, {"type", "Map2D"},
                {"tileGrid", {{"width", side}, {"height", side}, {"tileSize", 16}, {"walls", Json::array()}}},
                {"children", Json::array({std::move(layer)})}};
    auto objects = Json::array();
    objects.push_back(std::move(map));
    return {{"schema", 1}, {"id", "baseline"}, {"objects", std::move(objects)}};
}

double measureOpen(const cn::Project& project, const cn::fs::path& path) {
    return milliseconds([&] {
        const cn::Document doc(path, [&](Json& data) { cn::loadSceneMapFiles(project, data); });
        const auto* map = cn::editingMap(doc);
        if (!map) throw std::runtime_error("No map in " + path.string());
        const auto world = cn::loadSceneMap2D(project, doc.data.at("objects"), *map);
        if (world.columns < 1 || world.rows < 1) throw std::runtime_error("Empty map during baseline");
    });
}

Json run(const cn::Project& project, std::string_view scene, const cn::fs::path& scratch,
         int side, int strokes) {
    if (cn::fs::exists(cn::fs::symlink_status(scratch)))
        throw std::runtime_error("Choose a new path for the synthetic baseline scene");
    cn::writeJson(scratch, makeScene(side));
    std::vector<double> authored, dense, edits, undo;
    for (int i = 0; i < repetitions; ++i) {
        authored.push_back(measureOpen(project, project.scenePath(scene)));
        dense.push_back(measureOpen(project, scratch));
    }

    cn::Document doc(scratch);
    for (int y = 0; y < strokes; ++y) {
        std::array<cn::RoomCell, tilesPerStroke> stroke;
        for (int x = 0; x < static_cast<int>(stroke.size()); ++x) stroke[x] = {x, y};
        edits.push_back(milliseconds([&] { cn::studio::paintTiles(project, doc, layerId, stroke, 0); }));
    }
    const auto& layer = *cn::findNode(doc.data.at("objects"), layerId);
    if (layer.at("children").size() != std::size_t(side * side - strokes * tilesPerStroke))
        throw std::runtime_error("The brush did not erase exactly eight tiles per stroke");
    for (int i = 0; i < strokes; ++i) {
        undo.push_back(milliseconds([&] {
            if (!doc.undo()) throw std::runtime_error("Baseline stroke has no Undo entry");
        }));
    }
    if (doc.dirty()) throw std::runtime_error("Undo did not restore the synthetic map");
    return {{"scene", scene}, {"denseSide", side}, {"strokes", strokes}, {"tilesPerStroke", tilesPerStroke},
            {"authoredDocumentAndWorld", summary(std::move(authored))},
            {"denseDocumentAndWorld", summary(std::move(dense))},
            {"brush", summary(std::move(edits))}, {"undo", summary(std::move(undo))}};
}

}

int main(int argc, char** argv) {
    try {
        if (argc != 6)
            throw std::runtime_error("Usage: cne_engine_baseline <project> <scene> <new-scratch.scene> <side> <strokes>");
        const auto project = cn::Project::open(argv[1]);
        const auto side = parseCount(argv[4], 8, 256);
        const auto strokes = parseCount(argv[5], 0, std::min(side, 32));
        std::cout << run(project, argv[2], argv[3], side, strokes).dump(2) << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Engine baseline: " << error.what() << '\n';
        return 1;
    }
}
