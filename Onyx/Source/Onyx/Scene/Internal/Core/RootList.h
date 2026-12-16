#pragma once

#include "Onyx/Scene/EnTT.h"

#include <cstddef>
#include <span>
#include <vector>

// The ordered roots of a scene and the sibling search that roots and Children share (Design/Scene.md §5, §5.1;
// docs/Decisions.md Q-k). Module-private (Arch D28).
namespace Onyx::Utils {

	// The index of sibling in siblings, scanning from both ends at once, so the first and the last sibling cost O(1)
	// and any other O(min(index, size - index)); siblings.size() when sibling is absent
	template<typename T>
	size_t FindSibling(std::span<const T> siblings, const T& sibling)
	{
		size_t low = 0;
		size_t high = siblings.size();
		while (low < high)
		{
			if (siblings[low] == sibling)
				return low;
			low++;
			if (low == high)
				break;
			high--;
			if (siblings[high] == sibling)
				return high;
		}
		return siblings.size();
	}

	// The roots of one scene in sibling order. The roots fill a vector from a head offset on, so appending and removing
	// at either end cost O(1) amortized: removing the first root only advances the head, and inserting a first root
	// takes a free slot before it, the free front growing by the root count when it runs out. Any other position shifts
	// the shorter side, O(min(index, size - index)). The free front is given back once it exceeds twice the root count,
	// so memory stays proportional to the largest root count. Never std::deque: MSVC's deque blocks hold 16 bytes, a
	// few handles each. Indices are sibling indices; spans are invalidated by the next change. Main thread only, like
	// its Scene (Arch §6).
	class RootList
	{
	public:
		size_t GetSize() const { return m_Slots.size() - m_Head; }
		bool IsEmpty() const { return GetSize() == 0; }
		// Every root in sibling order
		std::span<const entt::entity> GetRoots() const
		{
			return std::span<const entt::entity>(m_Slots).subspan(m_Head);
		}

		// The sibling index of root (FindSibling); GetSize() when root is no root
		size_t Find(entt::entity root) const;
		// Inserts root before the root at index, which is at most GetSize() (asserted): GetSize() appends
		void Insert(size_t index, entt::entity root);
		// Removes the root at index, which is below GetSize() (asserted)
		void Erase(size_t index);
	private:
		// Frees slots before the first root: as many as there are roots, at least MinimumFreeFront
		void GrowFront();
		// Gives the free front back once it exceeds twice the root count and MinimumFreeFront
		void ShrinkFront();
	private:
		static constexpr size_t MinimumFreeFront = 8;

		std::vector<entt::entity> m_Slots; // Free slots (entt::null) before m_Head, then the roots
		size_t m_Head = 0;                 // The index of the first root in m_Slots
	};

}
