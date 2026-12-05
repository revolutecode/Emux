#pragma once

#include "Emux/Compiler/AttrList.hpp"
#include "Emux/Compiler/Token.hpp"

namespace Emux
{

struct Scope
{
    Token Name;
    AttrList Attrs;
};

}
