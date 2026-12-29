// =============================================================================
// OES Enterprise — what is kept small: a node packed until it is asked for again,
// a value many hold and one changes, a word of the program said once.
// =============================================================================

#include <gtest/gtest.h>

#include "core/fstring.h"
#include "core/serialize/dataBuilder.h"
#include "core/refCounter.h"

namespace {

// A frame as a view draws one: the same names over and over, a few words of its own.
ibDataNode Frame(int controls)
{
	ibDataNode frame;
	frame.SetValue(ibT("Title"), ibString(ibT("Goods")));
	for (int i = 0; i < controls; i++) {
		ibDataNode& control = frame.AddChild(17, i + 1);
		control.SetValue(ibT("Caption"), ibString::Format(ibT("Field %d"), i));
		control.SetValue(ibT("Visible"), true);
		control.SetValue(ibT("HorizontalAlignment"), i % 3);
	}
	return frame;
}

} // namespace

TEST(KeptNode, PackedIsTheSameNode)
{
	const ibDataNode frame = Frame(200);
	ibKeptNode kept = frame;
	EXPECT_TRUE(kept.Get() == frame);

	kept.Pack(std::chrono::seconds(0));
	EXPECT_FALSE(kept.IsEmpty());
	EXPECT_TRUE(kept.Get() == frame);
	EXPECT_TRUE(kept.Get() == frame) << "what is packed stays packed, and is read again";
	kept.Pack(std::chrono::seconds(0));   // …twice is once
	EXPECT_TRUE(kept.Get() == frame);
}

TEST(KeptNode, APartOfANodeIsKeptAlone)
{
	ibDataNode whole;
	whole.Child(ibT("View")) = Frame(20);
	whole.SetValue(ibT("Status"), ibString(ibT("ready")));
	const auto view = whole.FindChild(ibT("View"));
	ASSERT_TRUE(view.has_value());

	ibKeptNode kept = *view;
	kept.Pack(std::chrono::seconds(0));
	EXPECT_TRUE(kept.Get() == *view);
	EXPECT_FALSE(kept.Get().Has(ibT("Status")));
}

TEST(KeptNode, NoneIsAnEmptyNode)
{
	ibKeptNode none;
	EXPECT_TRUE(none.IsEmpty());
	none.Pack(std::chrono::seconds(0));
	EXPECT_TRUE(none.IsEmpty());
	EXPECT_TRUE(none.Get().Fields().empty());

	none = Frame(1);
	EXPECT_FALSE(none.IsEmpty());
	none.Clear();
	EXPECT_TRUE(none.IsEmpty());
}

TEST(SharedValue, ACopyIsTheSameUntilOneChanges)
{
	struct Look { int m_width = 7; bool operator==(const Look&) const = default; };

	ibSharedValue<Look> first;
	EXPECT_EQ(first->m_width, 7) << "never changed, it reads as a new one";

	first.Edit().m_width = 1;
	const ibSharedValue<Look> second = first;
	EXPECT_EQ(&*second, &*first) << "one value, two holders";

	first.Edit().m_width = 2;
	EXPECT_EQ(second->m_width, 1) << "the other keeps its own";
	EXPECT_FALSE(first == second);
	const Look* const own = &*first;
	first.Edit().m_width = 1;
	EXPECT_EQ(&*first, own) << "held alone, it is changed where it is";
	EXPECT_TRUE(first == second) << "equal values are equal, held together or not";
}

TEST(SharedText, OneTextForTheSameWords)
{
	const ibString& first = ibSharedText(ibString(ibT("HorizontalAlignment")));
	const ibString& second = ibSharedText(ibString(ibT("HorizontalAlignment")));
	EXPECT_EQ(&first, &second);
	EXPECT_EQ(first, ibString(ibT("HorizontalAlignment")));
	EXPECT_NE(&first, &ibSharedText(ibString(ibT("horizontalalignment"))));
}
