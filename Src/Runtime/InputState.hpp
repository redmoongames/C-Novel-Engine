#pragma once

namespace cn {

struct ActionState {
    bool pressed=false;
    bool held=false;
    bool released=false;
    bool cancelled=false;
};

}
