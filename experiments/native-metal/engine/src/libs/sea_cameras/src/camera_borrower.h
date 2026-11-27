#pragma once

namespace storm_sea_cameras
{
// Inactive registered cameras also retain their character binding in saves.
bool ReferencesCharacter(int index);
// A displayed follow camera owns Z/X; the covered deck must not lift.
bool FollowOwnsZoomKeys();
}
