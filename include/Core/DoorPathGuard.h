#pragma once

// Works around a data race in the game's NPC pathfinding (crash of 2026-12-22, SE and AE alike).
//
// A PathingDoor caches the location of each of its two sides. The first request after the door is
// loaded fills the cache, without any lock, while other pathing threads may be reading it. A reader
// can then copy a pointer to a PathingCell that was just freed, and the game crashes on releasing it.
//
// Both getters are replaced: the location is worked out on a private copy of the door, and the cache
// itself is only read and written under a short lock. No game function runs while the lock is held.

namespace Krypton::Core::DoorPathGuard
{
	void Install();  // once, at kPostPostLoad; does nothing if the game code is not what is expected
}
