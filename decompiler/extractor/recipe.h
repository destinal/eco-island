#pragma once

// Mod Source "recipes": models of this mod that are cut from the game's own art ship as a recipe (*.glb.rcp)
// that only says which game vertex / image / animation row of the player's decompiled game files each part
// comes from. resolve_recipes() rebuilds the real .glb next to each recipe from the player's own
// decompiler_out, before the level build. No game data is in a recipe. (Writer: tools/modsrc/recipe.py.)

#include "common/util/FileUtil.h"

// rebuild every *.glb.rcp under assets_dir from decompiler_out (decompiler_out/jak1).
// skips a model whose .glb is newer than its recipe. returns the number of recipes that failed.
int resolve_recipes(const fs::path& assets_dir, const fs::path& decompiler_out, bool force = false);

// one recipe -> one glb. throws std::runtime_error with a readable message on a bad / mismatched source.
void resolve_recipe(const fs::path& recipe, const fs::path& out_glb, const fs::path& decompiler_out);
