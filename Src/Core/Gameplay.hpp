#pragma once

#include "Core/Project.hpp"

namespace cn {

struct VariableRef {
    enum class Scope { Game, Scene };
    Scope scope;
    std::string name;
};

struct InteractionAction {
    enum class Kind { SetVariable, ToggleVariable, StartNovel, LoadScene, ToggleLight };
    Kind kind;
    VariableRef variable{VariableRef::Scope::Game, {}};
    Json value;
    std::string target, spawn;
};

Json variableDefaults(const Json& document);
VariableRef readVariableRef(const Json& item);
const Json& variable(const VariableRef& ref, const Json& game, const Json& scene);
void setVariable(const VariableRef& ref, Json& game, Json& scene, const Json& value);
std::vector<InteractionAction> readInteraction(const Json& node, const Json& game, const Json& scene);

}
