/*
 *  Created by LuckyNeko on 19/06/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#pragma once

#include <string>

namespace acm
{
	// A failure as a value: empty on success, otherwise why. Each call that returns one is
	// [[nodiscard]] on its own, not through this class, because a command buffer's recording
	// calls may go unchecked one by one: its sticky error() keeps their first rejection.
	class Error
	{
	public:
		Error() = default;
		explicit Error(std::string msg)
			: m(std::move(msg))
		{
		}

		explicit operator bool() const { return !m.empty(); }
		bool ok() const { return m.empty(); }
		const std::string& message() const { return m; }

	private:
		std::string m;
	};
} // namespace acm
