#include "Core/Gameplay.hpp"

#include <algorithm>
#include <stdexcept>

namespace cn {
namespace {

bool validName(std::string_view name) {
    constexpr auto letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
    constexpr auto characters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
    return !name.empty() && name.find_first_of(letters) == 0 && name.find_first_not_of(characters) == std::string_view::npos;
}

bool sameType(const Json& a, const Json& b) {
    return (a.is_boolean() && b.is_boolean()) || (a.is_number_integer() && b.is_number_integer()) ||
           (a.is_string() && b.is_string());
}

}

Json variableDefaults(const Json& document) {
    auto values = document.value("variables", Json::object());
    if (!values.is_object()) throw std::runtime_error("Variables must be an object");
    for (const auto& [name, value] : values.items()) {
        if (!validName(name)) throw std::runtime_error("Invalid variable name: " + name);
        if (!sameType(value, value)) throw std::runtime_error("Variable must be a boolean, integer or string: " + name);
    }
    return values;
}

VariableRef readVariableRef(const Json& item) {
    const auto scope = item.at("scope").get<std::string>();
    const auto name = item.at("name").get<std::string>();
    if (scope != "game" && scope != "scene") throw std::runtime_error("Variable scope must be game or scene");
    if (!validName(name)) throw std::runtime_error("Invalid variable name: " + name);
    return {scope == "game" ? VariableRef::Scope::Game : VariableRef::Scope::Scene, name};
}

const Json& variable(const VariableRef& ref, const Json& game, const Json& scene) {
    const auto& variables = ref.scope == VariableRef::Scope::Game ? game : scene;
    const auto it = variables.find(ref.name);
    if (it == variables.end())
        throw std::runtime_error("Unknown " + std::string(ref.scope == VariableRef::Scope::Game ? "game" : "scene") + " variable: " + ref.name);
    return *it;
}

void setVariable(const VariableRef& ref, Json& game, Json& scene, const Json& value) {
    if (!sameType(variable(ref, game, scene), value)) throw std::runtime_error("Variable type mismatch: " + ref.name);
    auto& variables = ref.scope == VariableRef::Scope::Game ? game : scene;
    variables.at(ref.name) = value;
}

std::vector<InteractionAction> readInteraction(const Json& node, const Json& game, const Json& scene) {
    using Kind = InteractionAction::Kind;
    const auto list = node.value("on_interaction", Json::array());
    if (!list.is_array()) throw std::runtime_error("on_interaction must be a list of actions");
    std::vector<InteractionAction> actions;
    for (const auto& action : list) {
        const auto kind = action.at("type").get<std::string>();
        InteractionAction result{};
        if (kind == "set_variable" || kind == "toggle_variable") {
            result.variable = readVariableRef(action.at("variable"));
            const auto& initial = variable(result.variable, game, scene);
            if (kind == "toggle_variable") {
                if (!initial.is_boolean()) throw std::runtime_error("Toggle requires a boolean variable: " + result.variable.name);
                result.kind = Kind::ToggleVariable;
            } else {
                result.kind = Kind::SetVariable;
                result.value = action.at("value");
                if (!sameType(initial, result.value)) throw std::runtime_error("Variable type mismatch: " + result.variable.name);
            }
        } else {
            if (kind == "start_novel") result.kind = Kind::StartNovel;
            else if (kind == "load_scene") result.kind = Kind::LoadScene;
            else if (kind == "toggle_light") result.kind = Kind::ToggleLight;
            else throw std::runtime_error("Unknown interaction action: " + kind);
            result.target = action.at("target");
            if (result.kind == Kind::LoadScene) result.spawn = action.value("spawn", std::string{});
            if (result.target.empty()) throw std::runtime_error("Interaction action needs a target: " + kind);
        }
        if (!actions.empty() && actions.back().kind == Kind::LoadScene)
            throw std::runtime_error("Scene transition must be the last action in an interaction");
        actions.push_back(std::move(result));
    }
    return actions;
}

}
