#pragma once

#include "Core/Project.hpp"

class QWidget;

namespace cn::studio::qt {

std::optional<Json> editInteraction(QWidget* parent,const Project& project,const Document& document,
                                    const Json& actions,const char* event);

}
