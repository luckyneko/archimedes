/*
 *  Created by LuckyNeko on 22/12/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <tuple>
#include <utility>
#include <vector>

namespace acm
{
	// The public wrappers a recording holds, one list a kind, so that nothing it uses can be
	// destroyed before it is done with. `Wrappers` are the kinds it can hold, each named once
	// and copyable, with a backend() that says which resource a wrapper is for.
	//
	// clear() lets go of every wrapper and keeps the lists' memory for the next recording.
	// release(), destruction and being moved from let go of both. Not synchronized: the
	// recording it belongs to is not either.
	template <typename... Wrappers>
	class RetainList
	{
	public:
		// Lifetime
		RetainList() = default;
		RetainList(const RetainList&) = delete;
		RetainList& operator=(const RetainList&) = delete;
		RetainList(RetainList&& other) noexcept
			: m_held(std::exchange(other.m_held, Held{}))
		{
		}
		RetainList& operator=(RetainList&& other) noexcept
		{
			if (this != &other)
				m_held = std::exchange(other.m_held, Held{});
			return *this;
		}

		// Holding
		//
		// Holds `resource` in the list of its kind. A resource kept again while it is one of
		// the last two of its kind is held once, so a run of draws of one mesh, which binds a
		// vertex and an index buffer by turns, holds that mesh's two buffers and no more.
		template <typename Wrapper>
		void keep(const Wrapper& resource)
		{
			auto& list = std::get<std::vector<Wrapper>>(m_held);
			const size_t recent = std::min<size_t>(list.size(), 2);
			for (size_t back = 1; back <= recent; ++back)
			{
				if (list[list.size() - back].backend() == resource.backend())
					return;
			}
			list.push_back(resource);
		}

		void clear()
		{
			(std::get<std::vector<Wrappers>>(m_held).clear(), ...);
		}

		void release()
		{
			m_held = Held{};
		}

		// State
		//
		// What is held of one kind, in the order it was kept.
		template <typename Wrapper>
		const std::vector<Wrapper>& held() const
		{
			return std::get<std::vector<Wrapper>>(m_held);
		}

	private:
		using Held = std::tuple<std::vector<Wrappers>...>;

		Held m_held;
	};
} // namespace acm
