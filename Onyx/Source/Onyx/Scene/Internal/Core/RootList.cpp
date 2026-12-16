#include "oxpch.h"

#include "Onyx/Scene/Internal/Core/RootList.h"

#include "Onyx/Core/Assert.h"

#include <algorithm>
#include <cstddef>

namespace Onyx::Utils {

	namespace {

		// The value of a free slot
		constexpr entt::entity FreeSlot = entt::null;

		std::ptrdiff_t ToOffset(size_t index)
		{
			return static_cast<std::ptrdiff_t>(index);
		}

	}

	size_t RootList::Find(entt::entity root) const
	{
		return FindSibling(GetRoots(), root);
	}

	void RootList::Insert(size_t index, entt::entity root)
	{
		const size_t size = GetSize();
		OX_CORE_ASSERT(index <= size, "Root index {} is beyond the {} roots", index, size);
		if (index == size)
		{
			m_Slots.push_back(root);
			return;
		}
		if (index < size - index)
		{
			// The roots before index move one slot towards the front, into the free front
			if (m_Head == 0)
				GrowFront();
			const auto first = m_Slots.begin() + ToOffset(m_Head);
			std::move(first, first + ToOffset(index), first - 1);
			m_Head--;
			m_Slots[m_Head + index] = root;
			return;
		}
		m_Slots.insert(m_Slots.begin() + ToOffset(m_Head + index), root);
	}

	void RootList::Erase(size_t index)
	{
		const size_t size = GetSize();
		OX_CORE_ASSERT(index < size, "Root index {} is beyond the {} roots", index, size);
		if (index < size - 1 - index)
		{
			// The roots before index move one slot towards the back, and the first slot joins the free front
			const auto first = m_Slots.begin() + ToOffset(m_Head);
			std::move_backward(first, first + ToOffset(index), first + ToOffset(index + 1));
			m_Slots[m_Head] = FreeSlot;
			m_Head++;
		}
		else
		{
			m_Slots.erase(m_Slots.begin() + ToOffset(m_Head + index));
		}
		ShrinkFront();
	}

	void RootList::GrowFront()
	{
		const size_t freed = std::max(GetSize(), MinimumFreeFront);
		m_Slots.insert(m_Slots.begin(), freed, FreeSlot);
		m_Head += freed;
	}

	void RootList::ShrinkFront()
	{
		if (m_Head < MinimumFreeFront || m_Head <= 2 * GetSize())
			return;
		m_Slots.erase(m_Slots.begin(), m_Slots.begin() + ToOffset(m_Head));
		m_Head = 0;
	}

}
