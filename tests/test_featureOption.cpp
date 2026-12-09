// =============================================================================
// FEATURE OPTIONS — the rule that decides whether a member is available, and the set a member keeps.
//
// The rule is pure (featureOptionGate.h): a member of no option is available; a member of options is
// available while ANY of them is on; an option the application no longer has counts for nothing. The set lives on
// the member, like its sections (featureOptionHelper.h), in a chunk of its own.
//
// No database and no application: the rule takes plain sets and maps, and the set round-trips through
// the chunk writer and reader the metaobject header uses.
// =============================================================================

#include <gtest/gtest.h>

#include "backend/featureOptionHelper.h"
#include "backend/featureOption/featureOptionGate.h"

namespace {

// Opens the protected load / save pair, which the metaobject header calls.
class ibFeatureOptionProbe : public ibFeatureOptionObject {
public:
	bool Save(ibWriterMemory& writer) const { return SaveFeatureOptions(writer); }
	bool Load(ibReaderMemory& reader) { return LoadFeatureOptions(reader); }
};

} // namespace

TEST(FeatureOption, AMemberOfNoOptionIsAvailable)
{
	EXPECT_TRUE(ibFeatureOptionGate::IsMemberAvailable({}, { { ibAppMetaId(0, 10), false } }));
}

TEST(FeatureOption, AMemberOfAnOptionThatIsOffIsUnavailable)
{
	EXPECT_FALSE(ibFeatureOptionGate::IsMemberAvailable({ ibAppMetaId(0, 10) }, { { ibAppMetaId(0, 10), false } }));
}

TEST(FeatureOption, AMemberOfAnOptionThatIsOnIsAvailable)
{
	EXPECT_TRUE(ibFeatureOptionGate::IsMemberAvailable({ ibAppMetaId(0, 10) }, { { ibAppMetaId(0, 10), true } }));
}

// A field two parts of the system use is needed while either of them is used.
TEST(FeatureOption, OneOptionOnIsEnoughForAMemberOfTwo)
{
	EXPECT_TRUE(ibFeatureOptionGate::IsMemberAvailable({ ibAppMetaId(0, 10), ibAppMetaId(0, 20) }, { { ibAppMetaId(0, 10), false }, { ibAppMetaId(0, 20), true } }));
	EXPECT_FALSE(ibFeatureOptionGate::IsMemberAvailable({ ibAppMetaId(0, 10), ibAppMetaId(0, 20) }, { { ibAppMetaId(0, 10), false }, { ibAppMetaId(0, 20), false } }));
}

// An option deleted since the member was saved takes nothing away — and does not stand in for the others.
TEST(FeatureOption, AnOptionTheApplicationNoLongerHasCountsForNothing)
{
	EXPECT_TRUE(ibFeatureOptionGate::IsMemberAvailable({ ibAppMetaId(0, 99) }, { { ibAppMetaId(0, 10), false } }));
	EXPECT_FALSE(ibFeatureOptionGate::IsMemberAvailable({ ibAppMetaId(0, 99), ibAppMetaId(0, 10) }, { { ibAppMetaId(0, 10), false } }));
}

// An option works only under the one it requires: off above means off here, whatever its own value.
TEST(FeatureOption, AnOptionUnderOneThatIsOffIsOff)
{
	const auto effective = ibFeatureOptionGate::EffectiveValues(
		{ { ibAppMetaId(0, 1), false }, { ibAppMetaId(0, 2), true }, { ibAppMetaId(0, 3), true } },   // 1 warehouses, 2 bins, 3 serials
		{ { ibAppMetaId(0, 2), ibAppMetaId(0, 1) }, { ibAppMetaId(0, 3), ibAppMetaId(0, 2) } });                       // bins require warehouses, serials require bins

	EXPECT_FALSE(effective.at(ibAppMetaId(0, 1)));
	EXPECT_FALSE(effective.at(ibAppMetaId(0, 2)));
	EXPECT_FALSE(effective.at(ibAppMetaId(0, 3)));   // two steps up the chain

}

TEST(FeatureOption, AnOptionUnderOneThatIsOnKeepsItsOwnValue)
{
	const auto effective = ibFeatureOptionGate::EffectiveValues(
		{ { ibAppMetaId(0, 1), true }, { ibAppMetaId(0, 2), true }, { ibAppMetaId(0, 3), false } }, { { ibAppMetaId(0, 2), ibAppMetaId(0, 1) }, { ibAppMetaId(0, 3), ibAppMetaId(0, 1) } });
	EXPECT_TRUE(effective.at(ibAppMetaId(0, 2)));
	EXPECT_FALSE(effective.at(ibAppMetaId(0, 3)));
}

// A chain that comes back to itself stops there instead of walking forever; a requirement the
// application no longer has counts for nothing.
TEST(FeatureOption, ALoopOrAMissingRequirementEndsTheChain)
{
	const auto looped = ibFeatureOptionGate::EffectiveValues({ { ibAppMetaId(0, 1), true }, { ibAppMetaId(0, 2), true } }, { { ibAppMetaId(0, 1), ibAppMetaId(0, 2) }, { ibAppMetaId(0, 2), ibAppMetaId(0, 1) } });
	EXPECT_TRUE(looped.at(ibAppMetaId(0, 1)));
	EXPECT_TRUE(looped.at(ibAppMetaId(0, 2)));

	const auto missing = ibFeatureOptionGate::EffectiveValues({ { ibAppMetaId(0, 1), true } }, { { ibAppMetaId(0, 1), ibAppMetaId(0, 99) } });
	EXPECT_TRUE(missing.at(ibAppMetaId(0, 1)));
}

// With no application running (this test), everything is available: the gate belongs to the enterprise run.
TEST(FeatureOption, OutsideTheRunningApplicationEverythingIsAvailable)
{
	EXPECT_TRUE(ibFeatureOptionGate::IsAvailable(nullptr));
	EXPECT_FALSE(ibFeatureOptionGate::AnyUnavailable(nullptr));
}

TEST(FeatureOption, TheSetAMemberKeepsSurvivesWriteAndRead)
{
	ibFeatureOptionProbe written;
	written.SetFeatureOption(ibAppMetaId(0, 10));
	written.SetFeatureOption(ibAppMetaId(0, 20));
	written.SetFeatureOption(ibAppMetaId(0, 20), false);
	written.SetFeatureOption(ibAppMetaId(0, 30));

	ibWriterMemory writer;
	ASSERT_TRUE(written.Save(writer));

	const ibMemoryBuffer blob = writer.buffer();   // held: a reader never reads a buffer that is already gone
	ibReaderMemory reader(blob);
	ibFeatureOptionProbe read;
	ASSERT_TRUE(read.Load(reader));

	EXPECT_EQ(read.GetFeatureOptions(), (std::set<ibAppMetaId>{ ibAppMetaId(0, 10), ibAppMetaId(0, 30) }));
	EXPECT_TRUE(read.IsInFeatureOption(ibAppMetaId(0, 10)));
	EXPECT_FALSE(read.IsInFeatureOption(ibAppMetaId(0, 20)));
}

// An application saved before the mechanism existed has no such chunk: reading it is not an error, and a
// member made fresh belongs to nothing.
TEST(FeatureOption, AnAbsentChunkIsNotAnError)
{
	ibMemoryBuffer none;
	ibReaderMemory reader(none);
	ibFeatureOptionProbe read;
	ASSERT_TRUE(read.Load(reader));
	EXPECT_TRUE(read.GetFeatureOptions().empty());
}
