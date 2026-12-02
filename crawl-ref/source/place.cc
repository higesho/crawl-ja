/**
 * @file
 * @brief Place related functions.
**/

#include "AppHdr.h"

#include "place.h"

#include "branch.h"
#include "database.h"
#include "libutil.h"
#include "player.h"
#include "stringutil.h"

// Prepositional form of branch level name. For example, "in the
// Vestibule of Hell" or "on level 3 of the Dungeon".
// 日本語版では前置詞なしの表示用の場所名(「迷宮の3階」「地獄の門」)を返す。
// 英語の場所名が必要なら level_id::describe() を使う。
string prep_branch_level_name(level_id id)
{
    const string branch = branch_name_j(branches[id.branch].longname);
    if (brdepth[id.branch] == 1)
        return branch;
    return make_stringf(jtransc("Level %s of %s"), branch.c_str(),
                        to_string(id.depth).c_str());
}

bool single_level_branch(branch_type branch)
{
    return branch >= 0 && branch < NUM_BRANCHES
           && brdepth[branch] == 1;
}

int absdungeon_depth(branch_type branch, int subdepth)
{
    // Necropolis always counts as the same depth of whatever location it was
    // entered from.
    if (branch == BRANCH_NECROPOLIS)
    {
        // Protection against wizmode shenanigans
        if (you.level_stack.empty()
            || you.level_stack.back().id.branch == BRANCH_NECROPOLIS)
        {
            return 1;
        }
        return you.level_stack.back().id.absdepth();
    }
    else
        return branches[branch].absdepth + subdepth - 1;
}

vector<level_id> all_dungeon_ids()
{
    vector<level_id> out;
    for (branch_iterator it; it; ++it)
    {
        for (int depth = 1; depth <= brdepth[it->id]; depth++)
            out.emplace_back(it->id, depth);
    }
    return out;
}

bool is_level_on_stack(level_id lev)
{
    for (int i = you.level_stack.size() - 1; i >= 0; i--)
        if (you.level_stack[i].id == lev)
            return true;

    return false;
}

// Returns true if the player is either in a branch or the branch is somewhere
// on the level stack above them.
bool player_in_branch_recursive(branch_type branch)
{
    // First, the trivial check.
    if (player_in_branch(branch))
        return true;

    // Then check all levels on the stack to see if any match this branch
    for (const level_pos& lv : you.level_stack)
        if (lv.id.branch == branch)
            return true;

    return false;
}
