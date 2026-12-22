/*
 *  Created by LuckyNeko on 22/12/2026.
 *  Copyright 2026 LuckyNeko
 *
 *  Distributed under the MIT Software License
 *  (See accompanying file LICENSE)
 */

#include "archimedes/RetainList.h"

#include <catch2/catch_all.hpp>
#include <memory>
#include <utility>
#include <vector>

namespace acmtest
{
	// Stands in for a public wrapper: a copyable handle, two of which are for one resource when
	// their backends are the same. `Kind` makes it as many types as a test needs.
	template <int Kind>
	class Handle
	{
	public:
		Handle()
			: m_resource(std::make_shared<int>(Kind))
		{
		}

		const int* backend() const { return m_resource.get(); }
		// How many handles there are for the resource, this one included.
		long count() const { return m_resource.use_count(); }

	private:
		std::shared_ptr<int> m_resource;
	};

	using Mesh = Handle<0>;
	using Paint = Handle<1>;
	using List = acm::RetainList<Mesh, Paint>;

	template <typename Wrapper>
	std::vector<const int*> backendsOf(const List& list)
	{
		std::vector<const int*> backends;
		for (const Wrapper& wrapper : list.held<Wrapper>())
			backends.push_back(wrapper.backend());
		return backends;
	}
} // namespace acmtest

TEST_CASE("RetainList holds a resource once while it is among the last two of its kind", "[acm][unit]")
{
	const acmtest::Mesh a, b, c;
	acmtest::List list;

	// Two by turns, as a mesh's vertex and index buffers are bound.
	for (int draw = 0; draw < 3; ++draw)
	{
		list.keep(a);
		list.keep(b);
	}
	CHECK(acmtest::backendsOf<acmtest::Mesh>(list) == std::vector<const int*>{a.backend(), b.backend()});
	CHECK(a.count() == 2);

	// A copy is for the same resource.
	list.keep(acmtest::Mesh(b));
	CHECK(b.count() == 2);

	// After one other it is still among the last two; after two others it is held again.
	list.keep(c);
	list.keep(b);
	CHECK(acmtest::backendsOf<acmtest::Mesh>(list) == std::vector<const int*>{a.backend(), b.backend(), c.backend()});
	list.keep(a);
	CHECK(acmtest::backendsOf<acmtest::Mesh>(list) == std::vector<const int*>{a.backend(), b.backend(), c.backend(), a.backend()});
	CHECK(a.count() == 3);
}

TEST_CASE("RetainList keeps each kind apart, in the order it was kept", "[acm][unit]")
{
	const acmtest::Mesh a, b;
	const acmtest::Paint red, blue, green;
	acmtest::List list;
	CHECK(list.held<acmtest::Mesh>().empty());
	CHECK(list.held<acmtest::Paint>().empty());

	// The paints between do not push the first mesh out of the last two meshes.
	list.keep(a);
	list.keep(red);
	list.keep(blue);
	list.keep(green);
	list.keep(a);
	list.keep(b);
	CHECK(acmtest::backendsOf<acmtest::Mesh>(list) == std::vector<const int*>{a.backend(), b.backend()});
	CHECK(acmtest::backendsOf<acmtest::Paint>(list) == std::vector<const int*>{red.backend(), blue.backend(), green.backend()});
}

TEST_CASE("RetainList lets go of every handle when it is cleared, released or destroyed", "[acm][unit]")
{
	const acmtest::Mesh mesh;
	const acmtest::Paint paint;
	{
		acmtest::List list;
		list.keep(mesh);
		list.keep(paint);
		REQUIRE(mesh.count() == 2);
		REQUIRE(paint.count() == 2);

		SECTION("cleared, it keeps its memory")
		{
			const size_t capacity = list.held<acmtest::Mesh>().capacity();
			list.clear();
			CHECK(list.held<acmtest::Mesh>().capacity() == capacity);
			CHECK(mesh.count() == 1);
			CHECK(paint.count() == 1);

			// What was held before is not looked back at.
			list.keep(mesh);
			CHECK(mesh.count() == 2);
		}
		SECTION("released, it keeps nothing")
		{
			list.release();
			CHECK(list.held<acmtest::Mesh>().capacity() == 0);
			CHECK(list.held<acmtest::Paint>().capacity() == 0);
			CHECK(mesh.count() == 1);
			CHECK(paint.count() == 1);
		}
		SECTION("destroyed")
		{
		}
	}
	CHECK(mesh.count() == 1);
	CHECK(paint.count() == 1);
}

TEST_CASE("RetainList moved from holds nothing", "[acm][unit]")
{
	const acmtest::Mesh mesh, replaced;
	const acmtest::Paint paint;
	acmtest::List from;
	from.keep(mesh);
	from.keep(paint);

	acmtest::List to;
	SECTION("by construction")
	{
		acmtest::List made(std::move(from));
		CHECK(made.held<acmtest::Mesh>().size() == 1);
		to = std::move(made);
	}
	SECTION("by assignment, which lets go of what was there")
	{
		to.keep(replaced);
		to = std::move(from);
		CHECK(replaced.count() == 1);
	}
	CHECK(from.held<acmtest::Mesh>().capacity() == 0);
	CHECK(from.held<acmtest::Paint>().capacity() == 0);
	CHECK(acmtest::backendsOf<acmtest::Mesh>(to) == std::vector<const int*>{mesh.backend()});
	CHECK(mesh.count() == 2); // moved, not copied
	CHECK(paint.count() == 2);
}
