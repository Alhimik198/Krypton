#include "Core/DoorPathGuard.h"

namespace Krypton::Core::DoorPathGuard
{
	namespace
	{
		constexpr std::uint8_t kUnresolved = 1 << 1;  // Location::flags: not worked out yet

		// Plain views of the game's objects: copying them must not touch any reference count.
		struct Location  // BSPathingLocation
		{
			float         pos[3];       // 00
			std::uint32_t pad0C;        // 0C
			void*         navMeshInfo;  // 10
			void*         infoArray;    // 18
			void*         cell;         // 20 - counted reference (BSPathingCell)
			std::uint16_t triangle;     // 28
			std::uint8_t  flags;        // 2A
			std::uint8_t  clientData;   // 2B
			std::uint32_t pad2C;        // 2C
		};
		static_assert(sizeof(Location) == 0x30);
		static_assert(offsetof(Location, cell) == 0x20 && offsetof(Location, flags) == 0x2A);

		struct Door  // PathingDoor
		{
			void*         vtable;    // 00
			std::uint32_t refCount;  // 08
			std::uint32_t pad0C;     // 0C
			std::uint32_t formID;    // 10
			std::uint32_t handle;    // 14
			Location      side[2];   // 18, 48
		};
		static_assert(sizeof(Door) == 0x78);
		static_assert(offsetof(Door, side) == 0x18);

		void AddRef(void* a_cell)
		{
			if (a_cell) {
				_InterlockedIncrement(reinterpret_cast<volatile long*>(static_cast<std::byte*>(a_cell) + 8));
			}
		}

		void Release(void* a_cell)
		{
			if (a_cell && _InterlockedDecrement(reinterpret_cast<volatile long*>(static_cast<std::byte*>(a_cell) + 8)) == 0) {
				using Destroy = void* (*)(void*, std::uint32_t);
				(*static_cast<Destroy**>(a_cell))[0](a_cell, 1);
			}
		}

		class SpinLock
		{
		public:
			void lock()
			{
				for (int spins = 0; flag_.test_and_set(std::memory_order_acquire); ++spins) {
					if (spins < 64) {
						_mm_pause();
					} else {
						SwitchToThread();
					}
				}
			}
			void unlock() { flag_.clear(std::memory_order_release); }

		private:
			std::atomic_flag flag_{};
		};

		SpinLock& LockOf(const Door* a_door)
		{
			static std::array<SpinLock, 64> locks;
			return locks[(reinterpret_cast<std::uintptr_t>(a_door) >> 7) % locks.size()];
		}

		template <int Side>
		struct GetLocationHook  // bool PathingDoor::Get*Location(BSPathingLocation& a_out)
		{
			static bool thunk(Door* a_door, Location* a_out)
			{
				auto& cache = a_door->side[Side];
				auto& lock = LockOf(a_door);
				Door  copy;
				{
					std::scoped_lock lk(lock);
					copy = *a_door;
					if (!(cache.flags & kUnresolved)) {
						AddRef(copy.side[Side].cell);
					}
				}
				if (!(copy.side[Side].flags & kUnresolved)) {
					void* old = std::exchange(*a_out, copy.side[Side]).cell;
					Release(old);
					return true;
				}

				// Let the game work it out on the copy, which no other thread can see. The copy owns
				// no references: its cells are dropped before the call.
				copy.side[0].cell = nullptr;
				copy.side[1].cell = nullptr;
				const bool found = orig(&copy, a_out);

				void* drop = copy.side[Side].cell;  // the copy's reference, unless the cache takes it
				if (found && !(copy.side[Side].flags & kUnresolved)) {
					std::scoped_lock lk(lock);
					if ((cache.flags & kUnresolved) && a_door->formID == copy.formID) {
						drop = cache.cell;
						cache = copy.side[Side];
						a_door->handle = copy.handle;
					}
				}
				Release(drop);
				return found;
			}
			static inline bool (*orig)(Door*, Location*){ nullptr };
		};

		// Both getters test the "unresolved" bit of their side near the start:
		// movzx eax, byte ptr [rcx+disp] (AE) or test byte ptr [rcx+disp], 2 (SE).
		bool LooksRight(std::uintptr_t a_fn, std::uint8_t a_disp)
		{
			const auto* p = reinterpret_cast<const std::uint8_t*>(a_fn);
			for (std::size_t i = 0; i < 64; ++i) {
				if ((p[i] == 0x0F && p[i + 1] == 0xB6 && p[i + 2] == 0x41 && p[i + 3] == a_disp) ||
					(p[i] == 0xF6 && p[i + 1] == 0x41 && p[i + 2] == a_disp && p[i + 3] == kUnresolved)) {
					return true;
				}
			}
			return false;
		}
	}

	void Install()
	{
		constexpr std::size_t kFirst = 10;
		constexpr std::size_t kSecond = 11;

		static bool done = false;
		if (std::exchange(done, true)) {
			return;
		}
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PathingDoor[0] };
		const auto* slots = reinterpret_cast<const std::uintptr_t*>(vtbl.address());
		const auto  base = REL::Module::get().base();
		// The whole image: 1.6.1170 has two .text sections and REL::Module keeps only the last one.
		const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
		const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
		const auto  end = base + nt->OptionalHeader.SizeOfImage;
		const auto  inGame = [&](std::uintptr_t a_fn) { return a_fn >= base && a_fn < end; };
		if (!inGame(slots[kFirst]) || !inGame(slots[kSecond]) || !LooksRight(slots[kFirst], 0x42) || !LooksRight(slots[kSecond], 0x72)) {
			logger::warn("[DoorPathGuard] Not installed: the game's door code is not as expected (another plugin changed it?).");
			return;
		}
		const auto first = slots[kFirst] - base;
		const auto second = slots[kSecond] - base;
		GetLocationHook<0>::orig = reinterpret_cast<bool (*)(Door*, Location*)>(slots[kFirst]);
		GetLocationHook<1>::orig = reinterpret_cast<bool (*)(Door*, Location*)>(slots[kSecond]);
		vtbl.write_vfunc(kFirst, GetLocationHook<0>::thunk);
		vtbl.write_vfunc(kSecond, GetLocationHook<1>::thunk);
		logger::info("[DoorPathGuard] Installed: door locations in NPC pathfinding are read safely (SkyrimSE.exe+{:X}, +{:X}).", first, second);
	}
}
