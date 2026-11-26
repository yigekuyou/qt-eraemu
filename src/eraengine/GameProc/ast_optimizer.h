/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_AST_OPTIMIZER_H
#define ERAENGINE_GAMEPROC_AST_OPTIMIZER_H

struct ScriptData;

namespace astanalysis {
void optimizeAst(ScriptData& script);
}

#endif
