#include "game_updater.h"

#include <cstddef>

#ifndef CORSAIRS_GIT_COMMIT
#define CORSAIRS_GIT_COMMIT ""
#endif
#ifndef CORSAIRS_GIT_BASE
#define CORSAIRS_GIT_BASE ""
#endif
#ifndef CORSAIRS_GIT_TREE
#define CORSAIRS_GIT_TREE ""
#endif

namespace storm::game_updater
{

namespace
{
bool IsValidSha40(const char *s)
{
    if (s == nullptr)
        return false;
    for (std::size_t i = 0; i < 40; ++i)
    {
        const char c = s[i];
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!hex)
            return false;
    }
    return s[40] == '\0';
}
} // namespace

const char *CompiledGitCommit()
{
    static constexpr const char *kCommit = CORSAIRS_GIT_COMMIT;
    return IsValidSha40(kCommit) ? kCommit : "";
}

const char *CompiledGitBase()
{
    static constexpr const char *kBase = CORSAIRS_GIT_BASE;
    return IsValidSha40(kBase) ? kBase : "";
}

const char *CompiledGitTree()
{
    static constexpr const char *kTree = CORSAIRS_GIT_TREE;
    return IsValidSha40(kTree) ? kTree : "";
}

} // namespace storm::game_updater
