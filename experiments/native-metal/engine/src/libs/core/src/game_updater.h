#pragma once

#include <string>

namespace storm::game_updater
{

// Signed 40-character lowercase Git commit SHA baked into metal-engine at build time,
// or empty string when unavailable.
const char *InstalledGitCommit();
const char *InstalledGitBase();

// Non-blocking GitHub main-branch freshness check.
// Triggers at most one in-flight background request.
// Returns one of:
//   "checking"
//   "up_to_date"
//   "available:<7-char-sha>" only when main is a strict descendant
//   "error"
std::string CheckStatus(bool force_refresh);

// Stages update-corsairs.sh outside the .app bundle and opens it in Terminal.app.
// Returns true if Terminal launch succeeded (caller should exit the game cleanly).
bool LaunchUpdater();

} // namespace storm::game_updater
