#pragma once

#include <string>

namespace storm::game_updater
{

// Compile-time fallback Git metadata baked into build_commit.cpp.
const char *CompiledGitCommit();
const char *CompiledGitBase();
const char *CompiledGitTree();

// Effective 40-character lowercase Git commit SHA of the running bundle
// (prefers Contents/Resources/build-info.json, falls back to CompiledGitCommit()),
// or empty string when unavailable.
const char *InstalledGitCommit();
const char *InstalledGitBase();

// Non-blocking GitHub main-branch freshness check.
// Triggers at most one in-flight background request.
// Returns one of:
//   "checking"
//   "up_to_date"
//   "available:<7-char-sha>" only when main is strictly ahead of the installed build
//   "error"
std::string CheckStatus(bool force_refresh);

// Stages update-corsairs.sh outside the .app bundle and opens it in Terminal.app.
// Returns true if Terminal launch succeeded (caller should exit the game cleanly).
bool LaunchUpdater();

} // namespace storm::game_updater
